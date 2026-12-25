#pragma once
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <unordered_map>
#include "antlr4-runtime.h"
#include "CACTParser.h"

enum class BaseType { INT, FLOAT, DOUBLE, BOOL, CHAR, VOID, ERROR };

struct SType {
    BaseType base = BaseType::ERROR;
    std::vector<int> dims;
    bool isArray() const { return !dims.empty(); }
    bool isError() const { return base == BaseType::ERROR; }
    bool operator==(const SType& o) const { return base == o.base && dims == o.dims; }
    bool operator!=(const SType& o) const { return !(*this == o); }
};

struct Sym {
    std::string name;
    SType type;
    bool isConst = false;
};

struct FuncSig {
    std::string name;
    SType ret;
    std::vector<SType> params;
    bool builtin = false;
    bool defined = false;
};

class Semantic {
public:
    using Ctx = antlr4::ParserRuleContext;

    CACTParser::CompUnitContext* root = nullptr;
    int errors = 0;
    std::vector<std::map<std::string, Sym*>> scopes;
    std::vector<std::unique_ptr<Sym>> symStore;
    std::map<std::string, FuncSig> funcs;
    std::unordered_map<const Ctx*, SType> types;
    std::unordered_map<const Ctx*, Sym*> resolved;
    std::vector<Sym*> globals;
    SType curRet;
    int loopDepth = 0;

    bool analyze(CACTParser::CompUnitContext* r);
    Sym* lookup(const std::string& n);
    Sym* declare(const std::string& n, SType t, bool isConst, bool global);
    void err(const std::string& msg);

    void analyzeDecl(CACTParser::DeclContext* d, bool global);
    void analyzeConstDef(CACTParser::ConstDefContext* cd, BaseType bt, bool global);
    void analyzeVarDef(CACTParser::VarDefContext* vd, BaseType bt, bool global);
    void analyzeFuncDef(CACTParser::FuncDefContext* fd);
    void analyzeBlock(CACTParser::BlockContext* b, bool newScope);
    void analyzeStmt(CACTParser::StmtContext* s);

    SType analyzeExp(CACTParser::ExpContext* c);
    SType analyzeCond(CACTParser::CondContext* c);
    SType analyzeLOr(CACTParser::LOrExpContext* c);
    SType analyzeLAnd(CACTParser::LAndExpContext* c);
    SType analyzeEq(CACTParser::EqExpContext* c);
    SType analyzeRel(CACTParser::RelExpContext* c);
    SType analyzeAdd(CACTParser::AddExpContext* c);
    SType analyzeMul(CACTParser::MulExpContext* c);
    SType analyzeUnary(CACTParser::UnaryExpContext* c);
    SType analyzePrimary(CACTParser::PrimaryExpContext* c);
    SType analyzeLVal(CACTParser::LValContext* c);
    SType analyzeFuncCall(CACTParser::FuncCallContext* c);

    SType literalType(CACTParser::ConstInitValContext* c);
    void validateInit(const SType& t, CACTParser::ConstInitValContext* init);
    void validateArrayInit(const SType& t, CACTParser::ConstInitValContext* init);
    void validateNested(const std::vector<int>& dims, BaseType bt, CACTParser::ConstInitValContext* ctx);

    bool blockReturns(CACTParser::BlockContext* b);
    bool stmtReturns(CACTParser::StmtContext* s);
    static bool isBrace(CACTParser::ConstInitValContext* c);
};
