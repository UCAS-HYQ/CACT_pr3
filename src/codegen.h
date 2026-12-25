#pragma once
#include "semantic.h"
#include <sstream>
#include <string>
#include <vector>

class Codegen {
public:
    Semantic& sem;
    std::ostringstream out;
    int labelCounter = 0;
    std::vector<std::string> breakLabels;
    std::vector<std::string> continueLabels;

    explicit Codegen(Semantic& s) : sem(s) {}
    std::string generate(CACTParser::CompUnitContext* root);

    std::string newLabel() { return ".L" + std::to_string(labelCounter++); }
    void emit(const std::string& s) { out << "  " << s << "\n"; }
    static std::string typeName(BaseType b);
    static std::string dimsSuffix(const std::vector<int>& dims);

    void emitDef(const std::string& bt, const std::string& name, std::vector<int> dims, CACTParser::ConstInitValContext* init);
    void emitDecl(CACTParser::DeclContext* d);
    void emitInitLiteral(CACTParser::ConstInitValContext* c);
    void emitLiteralText(const std::string& text, BaseType bt);
    void emitInitStores(const std::string& name, const std::vector<int>& dims, CACTParser::ConstInitValContext* ctx, std::vector<int> prefix);
    void emitStoreAt(const std::string& name, const std::vector<int>& idx, CACTParser::ConstInitValContext* lit);

    void emitBlock(CACTParser::BlockContext* b, bool newScope);
    void emitStmt(CACTParser::StmtContext* s);
    void emitCond(CACTParser::CondContext* c);
    void emitExp(CACTParser::ExpContext* c);
    void emitLOr(CACTParser::LOrExpContext* c);
    void emitLAnd(CACTParser::LAndExpContext* c);
    void emitEq(CACTParser::EqExpContext* c);
    void emitRel(CACTParser::RelExpContext* c);
    void emitAdd(CACTParser::AddExpContext* c);
    void emitMul(CACTParser::MulExpContext* c);
    void emitUnary(CACTParser::UnaryExpContext* c);
    void emitPrimary(CACTParser::PrimaryExpContext* c);
    void emitFuncCall(CACTParser::FuncCallContext* c);
    void emitLValAddr(CACTParser::LValContext* c);
};
