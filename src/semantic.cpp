#include "semantic.h"
#include <iostream>

using antlr4::tree::ParseTree;
using antlr4::tree::TerminalNode;

static std::string firstTermText(const ParseTree* t) {
    if (!t || t->children.empty()) return std::string();
    if (auto* tn = dynamic_cast<TerminalNode*>(t->children[0])) return tn->getText();
    return std::string();
}

static bool isNumeric(BaseType b) {
    return b == BaseType::INT || b == BaseType::FLOAT || b == BaseType::DOUBLE;
}

static BaseType btypeFromText(const std::string& s) {
    if (s == "int") return BaseType::INT;
    if (s == "float") return BaseType::FLOAT;
    if (s == "double") return BaseType::DOUBLE;
    if (s == "bool") return BaseType::BOOL;
    if (s == "char") return BaseType::CHAR;
    if (s == "void") return BaseType::VOID;
    return BaseType::ERROR;
}

static SType errType() { return SType{BaseType::ERROR, {}}; }

void Semantic::err(const std::string& msg) {
    errors++;
    std::cerr << "semantic error: " << msg << std::endl;
}

Sym* Semantic::lookup(const std::string& n) {
    for (int i = (int)scopes.size() - 1; i >= 0; --i) {
        auto it = scopes[i].find(n);
        if (it != scopes[i].end()) return it->second;
    }
    return nullptr;
}

Sym* Semantic::declare(const std::string& n, SType t, bool isConst, bool global) {
    auto& cur = scopes.back();
    if (cur.count(n)) {
        err("redeclaration of " + n);
        return nullptr;
    }
    auto s = std::make_unique<Sym>();
    s->name = n;
    s->type = t;
    s->isConst = isConst;
    Sym* p = s.get();
    symStore.push_back(std::move(s));
    cur[n] = p;
    if (global) globals.push_back(p);
    return p;
}

bool Semantic::analyze(CACTParser::CompUnitContext* r) {
    root = r;
    auto addB = [&](const std::string& name, BaseType ret, const std::vector<SType>& ps) {
        FuncSig f;
        f.name = name;
        f.ret = SType{ret, {}};
        f.params = ps;
        f.builtin = true;
        f.defined = true;
        funcs[name] = f;
    };
    addB("print_int", BaseType::VOID, {SType{BaseType::INT, {}}});
    addB("print_float", BaseType::VOID, {SType{BaseType::FLOAT, {}}});
    addB("print_double", BaseType::VOID, {SType{BaseType::DOUBLE, {}}});
    addB("print_bool", BaseType::VOID, {SType{BaseType::BOOL, {}}});
    addB("print_char", BaseType::VOID, {SType{BaseType::CHAR, {}}});
    addB("get_int", BaseType::INT, {});
    addB("get_float", BaseType::FLOAT, {});
    addB("get_double", BaseType::DOUBLE, {});
    addB("get_char", BaseType::CHAR, {});

    scopes.push_back({});
    int mainCount = 0;
    for (auto* ch : r->children) {
        if (auto* d = dynamic_cast<CACTParser::DeclContext*>(ch)) {
            analyzeDecl(d, true);
        } else if (auto* fd = dynamic_cast<CACTParser::FuncDefContext*>(ch)) {
            if (fd->ID()->getText() == "main") mainCount++;
            analyzeFuncDef(fd);
        }
    }
    if (mainCount != 1) err("main must be defined exactly once");
    scopes.pop_back();
    return errors == 0;
}

void Semantic::analyzeDecl(CACTParser::DeclContext* d, bool global) {
    if (auto* cd = d->constDecl()) {
        BaseType bt = btypeFromText(cd->bType()->getText());
        for (auto* cdef : cd->constDef()) analyzeConstDef(cdef, bt, global);
    } else if (auto* vd = d->varDecl()) {
        BaseType bt = btypeFromText(vd->bType()->getText());
        for (auto* vdef : vd->varDef()) analyzeVarDef(vdef, bt, global);
    }
}

void Semantic::analyzeConstDef(CACTParser::ConstDefContext* cd, BaseType bt, bool global) {
    std::string name = cd->ID()->getText();
    SType t;
    t.base = bt;
    for (auto* tn : cd->INTEGER()) t.dims.push_back((int)std::stoll(tn->getText(), nullptr, 0));
    validateInit(t, cd->constInitVal());
    declare(name, t, true, global);
}

void Semantic::analyzeVarDef(CACTParser::VarDefContext* vd, BaseType bt, bool global) {
    std::string name = vd->ID()->getText();
    SType t;
    t.base = bt;
    for (auto* tn : vd->INTEGER()) t.dims.push_back((int)std::stoll(tn->getText(), nullptr, 0));
    if (vd->constInitVal()) validateInit(t, vd->constInitVal());
    declare(name, t, false, global);
}

bool Semantic::isBrace(CACTParser::ConstInitValContext* c) {
    if (!c || c->children.empty()) return false;
    auto* tn = dynamic_cast<TerminalNode*>(c->children[0]);
    return tn && tn->getText() == "{";
}

SType Semantic::literalType(CACTParser::ConstInitValContext* c) {
    for (auto* ch : c->children) {
        auto* tn = dynamic_cast<TerminalNode*>(ch);
        if (!tn) continue;
        std::string s = tn->getText();
        int tt = tn->getSymbol()->getType();
        if (tt == CACTParser::INTEGER) return SType{BaseType::INT, {}};
        if (tt == CACTParser::FLOAT_LITERAL) {
            bool isF = !s.empty() && (s.back() == 'f' || s.back() == 'F');
            return SType{isF ? BaseType::FLOAT : BaseType::DOUBLE, {}};
        }
        if (tt == CACTParser::CHAR_LITERAL) return SType{BaseType::CHAR, {}};
        if (s == "true" || s == "false") return SType{BaseType::BOOL, {}};
    }
    return errType();
}

void Semantic::validateInit(const SType& t, CACTParser::ConstInitValContext* init) {
    if (!init) return;
    if (t.dims.empty()) {
        if (isBrace(init)) {
            err("scalar cannot be brace-initialized");
            return;
        }
        SType lt = literalType(init);
        if (lt.isError() || lt.base != t.base) err("initializer type mismatch");
    } else {
        if (!isBrace(init)) {
            err("array must be brace-initialized");
            return;
        }
        validateArrayInit(t, init);
    }
}

void Semantic::validateArrayInit(const SType& t, CACTParser::ConstInitValContext* init) {
    auto kids = init->constInitVal();
    if (kids.empty()) return;
    if (!isBrace(kids[0])) {
        long long cap = 1;
        for (int d : t.dims) cap *= d;
        if ((long long)kids.size() > cap) err("too many initializers");
        for (auto* k : kids) {
            if (isBrace(k)) { err("mix of flat and nested initializers"); continue; }
            SType lt = literalType(k);
            if (lt.base != t.base) err("initializer element type mismatch");
        }
    } else {
        validateNested(t.dims, t.base, init);
    }
}

void Semantic::validateNested(const std::vector<int>& dims, BaseType bt, CACTParser::ConstInitValContext* ctx) {
    auto kids = ctx->constInitVal();
    if (kids.empty()) return;
    if (dims.size() == 1) {
        if ((int)kids.size() > dims[0]) err("too many initializers");
        for (auto* k : kids) {
            if (isBrace(k)) { err("nested brace too deep"); continue; }
            SType lt = literalType(k);
            if (lt.base != bt) err("initializer element type mismatch");
        }
    } else {
        if ((int)kids.size() > dims[0]) err("too many initializers");
        std::vector<int> sub(dims.begin() + 1, dims.end());
        for (auto* k : kids) {
            if (!isBrace(k)) { err("nested initializer must use braces at every level"); continue; }
            validateNested(sub, bt, k);
        }
    }
}

void Semantic::analyzeFuncDef(CACTParser::FuncDefContext* fd) {
    std::string name = fd->ID()->getText();
    BaseType rt = btypeFromText(fd->funcType()->getText());
    SType ret{rt, {}};
    std::vector<SType> ptypes;
    for (auto* p : fd->funcFParam()) {
        BaseType bt = btypeFromText(p->bType()->getText());
        std::vector<int> dims;
        std::string txt = p->getText();
        int nb = 0;
        for (char ch : txt) if (ch == '[') nb++;
        if (nb > 0) {
            if ((int)p->INTEGER().size() < nb) dims.push_back(0);
            for (auto* t : p->INTEGER()) dims.push_back((int)std::stoll(t->getText(), nullptr, 0));
        }
        ptypes.push_back(SType{bt, dims});
    }
    if (funcs.count(name)) err("duplicate function: " + name);
    if (name == "main") {
        if (rt != BaseType::INT) err("main must return int");
        if (!ptypes.empty()) err("main must have no parameters");
    }
    FuncSig sig;
    sig.name = name;
    sig.ret = ret;
    sig.params = ptypes;
    sig.builtin = false;
    sig.defined = true;
    funcs[name] = sig;

    scopes.push_back({});
    size_t i = 0;
    for (auto* p : fd->funcFParam()) {
        declare(p->ID()->getText(), ptypes[i], false, false);
        i++;
    }
    SType saveRet = curRet;
    curRet = ret;
    analyzeBlock(fd->block(), false);
    if (rt != BaseType::VOID) {
        if (!blockReturns(fd->block())) err("not all control paths return a value in " + name);
    }
    curRet = saveRet;
    scopes.pop_back();
}

void Semantic::analyzeBlock(CACTParser::BlockContext* b, bool newScope) {
    if (newScope) scopes.push_back({});
    for (auto* item : b->blockItem()) {
        if (item->decl()) analyzeDecl(item->decl(), false);
        else if (item->stmt()) analyzeStmt(item->stmt());
    }
    if (newScope) scopes.pop_back();
}

void Semantic::analyzeStmt(CACTParser::StmtContext* s) {
    if (s->block()) { analyzeBlock(s->block(), true); return; }
    std::string first = firstTermText(s);
    if (first == "if") {
        SType ct = analyzeCond(s->cond());
        if (!ct.isError() && !(ct.base == BaseType::BOOL && ct.dims.empty())) err("if condition must be bool");
        analyzeStmt(s->stmt(0));
        if (s->stmt().size() > 1) analyzeStmt(s->stmt(1));
    } else if (first == "while") {
        SType ct = analyzeCond(s->cond());
        if (!ct.isError() && !(ct.base == BaseType::BOOL && ct.dims.empty())) err("while condition must be bool");
        loopDepth++;
        analyzeStmt(s->stmt(0));
        loopDepth--;
    } else if (first == "return") {
        if (s->exp()) {
            SType et = analyzeExp(s->exp());
            if (curRet.base == BaseType::VOID) err("void function cannot return a value");
            else if (!et.isError() && et != curRet) err("return type mismatch");
        } else {
            if (curRet.base != BaseType::VOID) err("non-void function must return a value");
        }
    } else if (first == "break" || first == "continue") {
        if (loopDepth == 0) err("break/continue outside loop");
    } else if (s->lVal()) {
        SType lt = analyzeLVal(s->lVal());
        SType et = analyzeExp(s->exp());
        Sym* sym = nullptr;
        auto it = resolved.find(s->lVal());
        if (it != resolved.end()) sym = it->second;
        if (!lt.isError() && lt.isArray()) err("cannot assign to array");
        if (sym && sym->isConst) err("cannot assign to const");
        if (!lt.isError() && !et.isError() && lt != et) err("assignment type mismatch");
    } else {
        if (s->exp()) analyzeExp(s->exp());
    }
}

bool Semantic::blockReturns(CACTParser::BlockContext* b) {
    for (auto* item : b->blockItem()) {
        if (item->stmt() && stmtReturns(item->stmt())) return true;
    }
    return false;
}

bool Semantic::stmtReturns(CACTParser::StmtContext* s) {
    if (s->block()) return blockReturns(s->block());
    std::string first = firstTermText(s);
    if (first == "return") return true;
    if (first == "if") {
        auto ss = s->stmt();
        if (ss.size() >= 2) return stmtReturns(ss[0]) && stmtReturns(ss[1]);
        return false;
    }
    if (first == "while") {
        if (s->cond() && s->cond()->getText() == "true") return true;
        return false;
    }
    return false;
}

SType Semantic::analyzeExp(CACTParser::ExpContext* c) {
    SType t = analyzeAdd(c->addExp());
    types[c] = t;
    return t;
}

SType Semantic::analyzeCond(CACTParser::CondContext* c) {
    SType t = analyzeLOr(c->lOrExp());
    types[c] = t;
    return t;
}

SType Semantic::analyzeLOr(CACTParser::LOrExpContext* c) {
    auto parts = c->lAndExp();
    SType t = analyzeLAnd(parts[0]);
    for (size_t i = 1; i < parts.size(); ++i) {
        SType r = analyzeLAnd(parts[i]);
        if (t.isError() || r.isError()) { t = errType(); continue; }
        if (!(t.base == BaseType::BOOL && t.dims.empty() && r.base == BaseType::BOOL && r.dims.empty())) {
            err("logical operator requires bool operands");
            t = errType();
            continue;
        }
        t = SType{BaseType::BOOL, {}};
    }
    types[c] = t;
    return t;
}

SType Semantic::analyzeLAnd(CACTParser::LAndExpContext* c) {
    auto parts = c->eqExp();
    SType t = analyzeEq(parts[0]);
    for (size_t i = 1; i < parts.size(); ++i) {
        SType r = analyzeEq(parts[i]);
        if (t.isError() || r.isError()) { t = errType(); continue; }
        if (!(t.base == BaseType::BOOL && t.dims.empty() && r.base == BaseType::BOOL && r.dims.empty())) {
            err("logical operator requires bool operands");
            t = errType();
            continue;
        }
        t = SType{BaseType::BOOL, {}};
    }
    types[c] = t;
    return t;
}

SType Semantic::analyzeEq(CACTParser::EqExpContext* c) {
    auto parts = c->relExp();
    SType t = analyzeRel(parts[0]);
    for (size_t i = 1; i < parts.size(); ++i) {
        SType r = analyzeRel(parts[i]);
        if (t.isError() || r.isError()) { t = errType(); continue; }
        if (!t.dims.empty() || !r.dims.empty()) { err("array operand not allowed"); t = errType(); continue; }
        if (t.base != r.base) { err("equality operand type mismatch"); t = errType(); continue; }
        t = SType{BaseType::BOOL, {}};
    }
    types[c] = t;
    return t;
}

SType Semantic::analyzeRel(CACTParser::RelExpContext* c) {
    auto parts = c->addExp();
    SType t = analyzeAdd(parts[0]);
    for (size_t i = 1; i < parts.size(); ++i) {
        SType r = analyzeAdd(parts[i]);
        if (t.isError() || r.isError()) { t = errType(); continue; }
        if (!t.dims.empty() || !r.dims.empty()) { err("array operand not allowed"); t = errType(); continue; }
        if (t.base != r.base || !isNumeric(t.base)) { err("relational operand type mismatch"); t = errType(); continue; }
        t = SType{BaseType::BOOL, {}};
    }
    types[c] = t;
    return t;
}

SType Semantic::analyzeAdd(CACTParser::AddExpContext* c) {
    auto parts = c->mulExp();
    SType t = analyzeMul(parts[0]);
    for (size_t i = 1; i < parts.size(); ++i) {
        SType r = analyzeMul(parts[i]);
        if (t.isError() || r.isError()) { t = errType(); continue; }
        if (t.isArray() || r.isArray()) { err("array operand not allowed in arithmetic"); t = errType(); continue; }
        if (t.base != r.base || !isNumeric(t.base)) { err("arithmetic operand type mismatch"); t = errType(); continue; }
    }
    types[c] = t;
    return t;
}

SType Semantic::analyzeMul(CACTParser::MulExpContext* c) {
    auto parts = c->unaryExp();
    SType t = analyzeUnary(parts[0]);
    for (size_t i = 1; i < parts.size(); ++i) {
        SType r = analyzeUnary(parts[i]);
        if (t.isError() || r.isError()) { t = errType(); continue; }
        if (t.isArray() || r.isArray()) { err("array operand not allowed in arithmetic"); t = errType(); continue; }
        if (t.base != r.base || !isNumeric(t.base)) { err("arithmetic operand type mismatch"); t = errType(); continue; }
    }
    types[c] = t;
    return t;
}

SType Semantic::analyzeUnary(CACTParser::UnaryExpContext* c) {
    SType t;
    if (c->primaryExp()) {
        t = analyzePrimary(c->primaryExp());
    } else {
        std::string op = firstTermText(c);
        SType sub = analyzeUnary(c->unaryExp());
        if (sub.isError()) t = errType();
        else if (op == "!") {
            if (!(sub.base == BaseType::BOOL && sub.dims.empty())) { err("! requires bool operand"); t = errType(); }
            else t = SType{BaseType::BOOL, {}};
        } else {
            if (!isNumeric(sub.base) || sub.isArray()) { err("unary +/- requires numeric operand"); t = errType(); }
            else t = sub;
        }
    }
    types[c] = t;
    return t;
}

SType Semantic::analyzePrimary(CACTParser::PrimaryExpContext* c) {
    SType t;
    if (c->exp()) t = analyzeExp(c->exp());
    else if (c->funcCall()) t = analyzeFuncCall(c->funcCall());
    else if (c->lVal()) t = analyzeLVal(c->lVal());
    else if (c->INTEGER()) t = SType{BaseType::INT, {}};
    else if (c->FLOAT_LITERAL()) {
        std::string s = c->FLOAT_LITERAL()->getText();
        bool isF = !s.empty() && (s.back() == 'f' || s.back() == 'F');
        t = SType{isF ? BaseType::FLOAT : BaseType::DOUBLE, {}};
    } else if (c->CHAR_LITERAL()) t = SType{BaseType::CHAR, {}};
    else {
        std::string s = c->getText();
        if (s == "true" || s == "false") t = SType{BaseType::BOOL, {}};
        else { err("invalid primary expression"); t = errType(); }
    }
    types[c] = t;
    return t;
}

SType Semantic::analyzeLVal(CACTParser::LValContext* c) {
    std::string name = c->ID()->getText();
    Sym* s = lookup(name);
    if (!s) {
        err("undeclared identifier: " + name);
        types[c] = errType();
        return errType();
    }
    resolved[c] = s;
    std::vector<int> dims = s->type.dims;
    BaseType bt = s->type.base;
    for (auto* e : c->exp()) {
        SType it = analyzeExp(e);
        if (!it.isError() && !(it.base == BaseType::INT && it.dims.empty())) err("array index must be int");
        if (dims.empty()) { err("subscript on non-array"); break; }
        dims.erase(dims.begin());
    }
    SType t{bt, dims};
    types[c] = t;
    return t;
}

SType Semantic::analyzeFuncCall(CACTParser::FuncCallContext* c) {
    std::string name = c->ID()->getText();
    auto it = funcs.find(name);
    std::vector<SType> at;
    for (auto* e : c->exp()) at.push_back(analyzeExp(e));
    if (it == funcs.end()) {
        err("undeclared function: " + name);
        types[c] = errType();
        return errType();
    }
    FuncSig& sig = it->second;
    if (at.size() != sig.params.size()) {
        err("argument count mismatch in call to " + name);
    } else {
        for (size_t i = 0; i < at.size(); ++i) {
            const SType& p = sig.params[i];
            const SType& a = at[i];
            if (a.isError()) continue;
            if (p.dims.empty()) {
                if (a != p) err("argument type mismatch in call to " + name);
            } else {
                if (!a.isArray() || a.base != p.base || a.dims.size() != p.dims.size()) {
                    err("array argument mismatch in call to " + name);
                    continue;
                }
                for (size_t j = (p.dims[0] == 0 ? 1 : 0); j < p.dims.size(); ++j) {
                    if (a.dims[j] != p.dims[j]) { err("array dimension mismatch in call to " + name); break; }
                }
            }
        }
    }
    types[c] = sig.ret;
    return sig.ret;
}
