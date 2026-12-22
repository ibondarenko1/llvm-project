//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "AvoidCArraysCheck.h"
#include "../utils/FileExtensionsUtils.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMapContext.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/TypeLoc.h"
#include "clang/ASTMatchers/ASTMatchFinder.h"
#include "clang/ASTMatchers/ASTMatchers.h"
#include "clang/Lex/Lexer.h"
#include "clang/Lex/PPCallbacks.h"
#include "clang/Lex/Preprocessor.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringExtras.h"
#include <memory>
#include <optional>
#include <string>

using namespace clang::ast_matchers;

namespace clang::tidy::modernize {

template <typename TargetType, typename NodeType>
static const TargetType *getAs(const NodeType *Node) {
  if constexpr (std::is_same_v<NodeType, DynTypedNode>)
    return Node->template get<TargetType>();
  else
    return dyn_cast<TargetType>(Node);
}

namespace {

AST_MATCHER(TypeLoc, hasValidBeginLoc) { return Node.getBeginLoc().isValid(); }

AST_MATCHER_P(TypeLoc, hasType, ast_matchers::internal::Matcher<Type>,
              InnerMatcher) {
  const Type *TypeNode = Node.getTypePtr();
  return TypeNode != nullptr &&
         InnerMatcher.matches(*TypeNode, Finder, Builder);
}

AST_MATCHER(RecordDecl, isExternCContext) { return Node.isExternCContext(); }

AST_MATCHER(ParmVarDecl, isArgvOfMain) {
  const DeclContext *DC = Node.getDeclContext();
  const auto *FD = dyn_cast<FunctionDecl>(DC);
  return FD ? FD->isMain() : false;
}

AST_MATCHER(TypeLoc, isWithinImplicitTemplateInstantiation) {
  const auto IsImplicitTemplateInstantiation = [](const auto *Node) {
    const auto IsImplicitInstantiation = [](const auto *Node) {
      return (Node != nullptr) && (Node->getTemplateSpecializationKind() ==
                                   TSK_ImplicitInstantiation);
    };
    return (IsImplicitInstantiation(getAs<CXXRecordDecl>(Node)) ||
            IsImplicitInstantiation(getAs<FunctionDecl>(Node)) ||
            IsImplicitInstantiation(getAs<VarDecl>(Node)));
  };

  DynTypedNodeList ParentNodes = Finder->getASTContext().getParents(Node);
  const NamedDecl *ParentDecl = nullptr;
  while (!ParentNodes.empty()) {
    const DynTypedNode &ParentNode = ParentNodes[0];
    if (IsImplicitTemplateInstantiation(&ParentNode))
      return true;

    // in case of a `NamedDecl` as parent node, it is more efficient to proceed
    // with the upward traversal via DeclContexts (see below) instead of via
    // parent nodes
    if ((ParentDecl = ParentNode.get<NamedDecl>()))
      break;

    ParentNodes = Finder->getASTContext().getParents(ParentNode);
  }

  if (ParentDecl != nullptr) {
    const DeclContext *DeclContext = ParentDecl->getDeclContext();
    while (DeclContext != nullptr) {
      if (IsImplicitTemplateInstantiation(DeclContext))
        return true;
      DeclContext = DeclContext->getParent();
    }
  }

  return false;
}

// An include below the declaration could cause the inserter to choose a
// position after the first use, or to find an existing but not yet visible
// <array>. Only offer fixes after the last include in the main file.
class MainFileIncludes : public PPCallbacks {
  const SourceManager &SM;
  SourceLocation &LastInclude;

public:
  MainFileIncludes(const SourceManager &SM, SourceLocation &LastInclude)
      : SM(SM), LastInclude(LastInclude) {}

  void InclusionDirective(SourceLocation Loc, const Token &, StringRef, bool,
                          CharSourceRange, OptionalFileEntryRef, StringRef,
                          StringRef, const Module *, bool,
                          SrcMgr::CharacteristicKind) override {
    if (SM.isWrittenInMainFile(Loc))
      LastInclude = Loc;
  }
};

// Only subscripting with the array on the left has the same syntax for
// std::array. All other uses, including decay at call sites, veto the fix.
class LocalArrayUses : public RecursiveASTVisitor<LocalArrayUses> {
  llvm::DenseMap<const VarDecl *, bool> &SubscriptOnly;
  llvm::SmallPtrSet<const DeclRefExpr *, 8> Allowed;

public:
  explicit LocalArrayUses(llvm::DenseMap<const VarDecl *, bool> &SubscriptOnly)
      : SubscriptOnly(SubscriptOnly) {}

  // Taking the address of a subscript can be used to form an end pointer.
  // std::array::operator[] requires an index strictly below the size.
  bool VisitUnaryOperator(UnaryOperator *Op) {
    if (Op->getOpcode() != UO_AddrOf)
      return true;
    const auto *Sub =
        dyn_cast<ArraySubscriptExpr>(Op->getSubExpr()->IgnoreParens());
    if (!Sub)
      return true;
    const auto *Ref =
        dyn_cast<DeclRefExpr>(Sub->getLHS()->IgnoreParenImpCasts());
    if (const auto *Var = Ref ? dyn_cast<VarDecl>(Ref->getDecl()) : nullptr)
      SubscriptOnly[Var] = false;
    return true;
  }

  bool VisitArraySubscriptExpr(ArraySubscriptExpr *Sub) {
    const auto *Ref =
        dyn_cast<DeclRefExpr>(Sub->getLHS()->IgnoreParenImpCasts());
    if (Ref && !Ref->getExprLoc().isMacroID() &&
        !Sub->getRBracketLoc().isMacroID())
      Allowed.insert(Ref);
    return true;
  }

  bool VisitDeclRefExpr(DeclRefExpr *Ref) {
    const auto *Var = dyn_cast<VarDecl>(Ref->getDecl());
    if (!Var || !Var->getType()->isArrayType())
      return true;
    // A use outside a subscript vetoes the fix regardless of traversal order.
    if (Allowed.contains(Ref))
      SubscriptOnly.try_emplace(Var, true);
    else
      SubscriptOnly[Var] = false;
    return true;
  }

  // Do not change capture types, even for a use in an unevaluated context.
  bool TraverseLambdaExpr(LambdaExpr *) { return false; }
};

} // namespace

std::optional<FixItHint> AvoidCArraysCheck::localArrayFix(const VarDecl *Var,
                                                          TypeLoc TL,
                                                          ASTContext &Context) {
  const auto &SM = Context.getSourceManager();
  if (!Var || !PP || !Context.getLangOpts().CPlusPlus17 ||
      Context.getCurrentNamedModule() || !Var->hasLocalStorage() ||
      Var->getStorageClass() != SC_None || Var->isConstexpr() ||
      Var->hasAttrs() || !Var->getIdentifier() ||
      !SM.isWrittenInMainFile(Var->getBeginLoc()) ||
      Var->getBeginLoc().isMacroID() || Var->getLocation().isMacroID())
    return std::nullopt;

  const SourceLocation Begin = Var->getBeginLoc();
  if (utils::isExpansionLocInHeaderFile(Begin, SM, getHeaderFileExtensions()) ||
      (LastInclude.isValid() &&
       SM.isBeforeInTranslationUnit(Begin, LastInclude)) ||
      PP->getMacroDefinitionAtLoc(PP->getIdentifierInfo("std"), Begin) ||
      PP->getMacroDefinitionAtLoc(PP->getIdentifierInfo("array"), Begin))
    return std::nullopt;

  const auto *Func = dyn_cast<FunctionDecl>(Var->getDeclContext());
  if (!Func || !Func->hasBody() || Func->isTemplated() || Func->isConstexpr())
    return std::nullopt;

  auto Parents = Context.getParents(*Var);
  const auto *Statement =
      Parents.size() == 1 ? Parents[0].get<DeclStmt>() : nullptr;
  if (!Statement || !Statement->isSingleDecl())
    return std::nullopt;

  auto Array = TL.getAs<ConstantArrayTypeLoc>();
  if (!Array || Array.getRBracketLoc().isInvalid() ||
      Array.getRBracketLoc().isMacroID() || !Array.getSizeExpr() ||
      !isa<IntegerLiteral>(Array.getSizeExpr()) ||
      Array.getSizeExpr()->getBeginLoc().isMacroID())
    return std::nullopt;

  const auto *Ty = Array.getTypePtr();
  const auto *Init = dyn_cast_or_null<InitListExpr>(Var->getInit());
  if (!Ty->getElementType()->isSpecificBuiltinType(BuiltinType::Int) ||
      Ty->getElementType().hasQualifiers() || Ty->getSize().isZero() || !Init ||
      Init->getBeginLoc().isMacroID())
    return std::nullopt;

  // Braces around a scalar may initialize the whole backing array instead.
  if (const auto *Written = Init->getSyntacticForm())
    Init = Written;
  for (const Expr *Element : Init->inits())
    if (isa<InitListExpr, DesignatedInitExpr>(Element))
      return std::nullopt;

  // Never drop comments or rewrite a macro, typedef or compound declarator.
  const std::string N = llvm::toString(Ty->getSize(), 10, false);
  const std::string Name = Var->getNameAsString();
  const auto Range = CharSourceRange::getTokenRange(Var->getBeginLoc(),
                                                    Array.getRBracketLoc());
  if (Lexer::getSourceText(Range, SM, Context.getLangOpts()) !=
      "int " + Name + "[" + N + "]")
    return std::nullopt;

  // Gather uses once for all arrays in the function. An interrupted traversal
  // cannot establish that every reference is a subscript.
  if (Func != LastFunction) {
    LastFunction = Func;
    SubscriptOnly.clear();
    if (!LocalArrayUses(SubscriptOnly).TraverseStmt(Func->getBody()))
      SubscriptOnly.clear();
  }
  if (!SubscriptOnly.lookup(Var))
    return std::nullopt;
  return FixItHint::CreateReplacement(Range,
                                      "::std::array<int, " + N + "> " + Name);
}

AvoidCArraysCheck::AvoidCArraysCheck(StringRef Name, ClangTidyContext *Context)
    : ClangTidyCheck(Name, Context), TidyContext(*Context),
      Inserter(Options.getLocalOrGlobal("IncludeStyle",
                                        utils::IncludeSorter::IS_LLVM),
               areDiagsSelfContained()),
      FixLocalArrays(Options.get("FixLocalArrays", false)),
      AllowStringArrays(Options.get("AllowStringArrays", false)) {}

void AvoidCArraysCheck::registerPPCallbacks(const SourceManager &SM,
                                            Preprocessor *MainPP,
                                            Preprocessor *) {
  if (!FixLocalArrays)
    return;
  PP = MainPP;
  PP->addPPCallbacks(std::make_unique<MainFileIncludes>(SM, LastInclude));
  Inserter.registerPreprocessor(PP);
}

void AvoidCArraysCheck::storeOptions(ClangTidyOptions::OptionMap &Opts) {
  Options.store(Opts, "FixLocalArrays", FixLocalArrays);
  Options.store(Opts, "IncludeStyle", Inserter.getStyle());
  Options.store(Opts, "AllowStringArrays", AllowStringArrays);
}

void AvoidCArraysCheck::registerMatchers(MatchFinder *Finder) {
  ast_matchers::internal::Matcher<TypeLoc> IgnoreStringArrayIfNeededMatcher =
      anything();
  if (AllowStringArrays)
    IgnoreStringArrayIfNeededMatcher =
        unless(typeLoc(loc(hasCanonicalType(incompleteArrayType(
                           hasElementType(isAnyCharacter())))),
                       hasParent(varDecl(hasInitializer(stringLiteral()),
                                         unless(parmVarDecl())))));

  Finder->addMatcher(
      typeLoc(hasValidBeginLoc(), hasType(arrayType()),
              optionally(hasParent(varDecl().bind("array_var"))),
              unless(anyOf(hasParent(parmVarDecl(isArgvOfMain())),
                           hasParent(varDecl(isExternC())),
                           hasParent(fieldDecl(
                               hasParent(recordDecl(isExternCContext())))),
                           hasAncestor(functionDecl(isExternC())),
                           isWithinImplicitTemplateInstantiation())),
              IgnoreStringArrayIfNeededMatcher)
          .bind("typeloc"),
      this);

  Finder->addMatcher(
      templateArgumentLoc(hasTypeLoc(
          typeLoc(hasType(arrayType())).bind("template_arg_array_typeloc"))),
      this);
}

void AvoidCArraysCheck::check(const MatchFinder::MatchResult &Result) {
  TypeLoc ArrayTypeLoc{};

  if (const auto *MatchedTypeLoc = Result.Nodes.getNodeAs<TypeLoc>("typeloc"))
    ArrayTypeLoc = *MatchedTypeLoc;

  if (const auto *TemplateArgArrayTypeLoc =
          Result.Nodes.getNodeAs<TypeLoc>("template_arg_array_typeloc"))
    ArrayTypeLoc = *TemplateArgArrayTypeLoc;

  assert(!ArrayTypeLoc.isNull());

  const auto *Var = Result.Nodes.getNodeAs<VarDecl>("array_var");
  const bool IsInParam = isa_and_nonnull<ParmVarDecl>(Var);
  const bool IsVLA = ArrayTypeLoc.getTypePtr()->isVariableArrayType();
  enum class RecommendType { Array, Vector, Span };
  SmallVector<const char *> RecommendTypes{};
  if (IsVLA) {
    RecommendTypes.push_back("'std::vector'");
  } else if (ArrayTypeLoc.getTypePtr()->isIncompleteArrayType() && IsInParam) {
    // in function parameter, we also don't know the size of
    // IncompleteArrayType.
    if (Result.Context->getLangOpts().CPlusPlus20) {
      RecommendTypes.push_back("'std::span'");
    } else {
      RecommendTypes.push_back("'std::array'");
      RecommendTypes.push_back("'std::vector'");
    }
  } else {
    RecommendTypes.push_back("'std::array'");
  }

  auto Warn =
      diag(ArrayTypeLoc.getBeginLoc(),
           "do not declare %select{C-style|C VLA}0 arrays, use %1 instead");
  Warn << IsVLA << llvm::join(RecommendTypes, " or ")
       << ArrayTypeLoc.getSourceRange();
  if (!FixLocalArrays || IsInParam || IsVLA)
    return;
  auto Fix = localArrayFix(Var, ArrayTypeLoc, *Result.Context);
  if (!Fix)
    return;

  // An ignored warning must not consume the only include insertion. Use a
  // separate NOLINT cache so the consumer still reports malformed directives.
  if (!areDiagsSelfContained()) {
    const auto &SM = *Result.SourceManager;
    const auto File = SM.getFileEntryRefForID(SM.getMainFileID());
    if (File && !TidyContext.passesLineFilter(
                    File->getName(),
                    SM.getExpansionLineNumber(ArrayTypeLoc.getBeginLoc())))
      return;
    SmallVector<tooling::Diagnostic, 1> Errors;
    if (NoLint.shouldSuppress(
            DiagnosticsEngine::Warning,
            Diagnostic(&Result.Context->getDiagnostics(), Warn), getID(),
            Errors, /*AllowIO=*/false,
            /*EnableNoLintBlocks=*/true))
      return;
  }
  Warn << *Fix << Inserter.createMainFileIncludeInsertion("<array>");
}

} // namespace clang::tidy::modernize
