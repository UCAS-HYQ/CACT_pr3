#include "codegen.h"
#include <cstdio>
#include <cmath>
#include <cstdint>

using antlr4::tree::ParseTree;
using antlr4::tree::TerminalNode;

static std::string firstTermText(const ParseTree* t) {
    if (!t || t->children.empty()) return std::string();
    if (auto* tn = dynamic_cast<TerminalNode*>(t->children[0])) return tn->getText();
    return std::string();
}

static std::vector<std::string> terminalTexts(const ParseTree* t) {
    std::vector<std::string> v;
    if (!t) return v;
    for (auto* ch : t->children) {
        if (auto* tn = dynamic_cast<TerminalNode*>(ch)) v.push_back(tn->getText());
    }
    return v;
}

static std::string binOpName(const std::string& op) {
    if (op == "+") return "add";
    if (op == "-") return "sub";
    if (op == "*") return "mul";
    if (op == "/") return "div";
    if (op == "%") return "mod";
    if (op == "==") return "eq";
    if (op == "!=") return "ne";
    if (op == "<") return "lt";
    if (op == ">") return "gt";
    if (op == "<=") return "le";
    if (op == ">=") return "ge";
    if (op == "&&") return "and";
    if (op == "||") return "or";
    return op;
}

static long long parseIntegerText(const std::string& s) {
    size_t i = 0;
    int sign = 1;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
        if (s[i] == '-') sign = -1;
        i++;
    }
    std::string rest = s.substr(i);
    long long v = std::stoll(rest, nullptr, 0);
    return sign * v;
}

static long long parseCharText(const std::string& s) {
    if (s.size() < 3) return 0;
    std::string in = s.substr(1, s.size() - 2);
    if (in.size() >= 2 && in[0] == '\\') {
        switch (in[1]) {
            case 'n': return 10;
            case 't': return 9;
            case '\\': return 92;
            case '\'': return 39;
            case '"': return 34;
            case '0': return 0;
            default: return (unsigned char)in[1];
        }
    }
    return (unsigned char)in[0];
}

static std::string fmtNum(double v, bool isFloat) {
    char buf[64];
    snprintf(buf, sizeof(buf), isFloat ? "%.9g" : "%.17g", isFloat ? (double)(float)v : v);
    return std::string(buf);
}

std::string Codegen::typeName(BaseType b) {
    switch (b) {
        case BaseType::INT: return "int";
        case BaseType::FLOAT: return "float";
        case BaseType::DOUBLE: return "double";
        case BaseType::BOOL: return "bool";
        case BaseType::CHAR: return "char";
        case BaseType::VOID: return "void";
        default: return "int";
    }
}

std::string Codegen::dimsSuffix(const std::vector<int>& dims) {
    std::string s;
    for (int d : dims) s += "[" + std::to_string(d) + "]";
    return s;
}

static std::vector<int> linearToIdx(int k, const std::vector<int>& dims) {
    std::vector<int> idx(dims.size());
    for (int i = (int)dims.size() - 1; i >= 0; --i) {
        int d = dims[i] > 0 ? dims[i] : 1;
        idx[i] = k % d;
        k /= d;
    }
    return idx;
}

static CACTParser::LValContext* extractLVal(CACTParser::ExpContext* e) {
    if (!e) return nullptr;
    auto* a = e->addExp();
    if (!a) return nullptr;
    auto ms = a->mulExp();
    if (ms.size() != 1) return nullptr;
    auto us = ms[0]->unaryExp();
    if (us.size() != 1) return nullptr;
    auto* p = us[0]->primaryExp();
    if (!p) return nullptr;
    return p->lVal();
}

void Codegen::emitLiteralText(const std::string& text, BaseType bt) {
    if (bt == BaseType::INT) {
        emit("PUSH int " + std::to_string(parseIntegerText(text)));
    } else if (bt == BaseType::CHAR) {
        emit("PUSH char " + std::to_string(parseCharText(text)));
    } else if (bt == BaseType::FLOAT) {
        double f = (double)std::stof(text);
        emit("PUSH float " + fmtNum(f, true));
    } else if (bt == BaseType::DOUBLE) {
        double d = std::stod(text);
        emit("PUSH double " + fmtNum(d, false));
    } else if (bt == BaseType::BOOL) {
        emit("PUSH bool " + text);
    }
}

void Codegen::emitInitLiteral(CACTParser::ConstInitValContext* c) {
    SType t = sem.literalType(c);
    emitLiteralText(c->getText(), t.base);
}

void Codegen::emitStoreAt(const std::string& name, const std::vector<int>& idx, CACTParser::ConstInitValContext* lit) {
    emit("ADDR " + name);
    for (int d : idx) {
        emit("PUSH int " + std::to_string(d));
        emit("INDEX");
    }
    emitInitLiteral(lit);
    emit("STORE");
}

void Codegen::emitInitStores(const std::string& name, const std::vector<int>& dims, CACTParser::ConstInitValContext* ctx, std::vector<int> prefix) {
    auto kids = ctx->constInitVal();
    if (kids.empty()) return;
    if (!Semantic::isBrace(kids[0])) {
        std::vector<int> rem(dims.begin() + prefix.size(), dims.end());
        for (size_t k = 0; k < kids.size(); ++k) {
            std::vector<int> idx = linearToIdx((int)k, rem);
            std::vector<int> full = prefix;
            full.insert(full.end(), idx.begin(), idx.end());
            if (full.size() == dims.size()) emitStoreAt(name, full, kids[k]);
        }
    } else {
        for (size_t j = 0; j < kids.size(); ++j) {
            std::vector<int> np = prefix;
            np.push_back((int)j);
            emitInitStores(name, dims, kids[j], np);
        }
    }
}

void Codegen::emitDef(const std::string& bt, const std::string& name, std::vector<int> dims, CACTParser::ConstInitValContext* init) {
    emit("DECL " + bt + " " + name + dimsSuffix(dims));
    if (init) {
        if (dims.empty()) {
            emit("ADDR " + name);
            emitInitLiteral(init);
            emit("STORE");
        } else {
            emitInitStores(name, dims, init, {});
        }
    }
}

void Codegen::emitDecl(CACTParser::DeclContext* d) {
    if (auto* cd = d->constDecl()) {
        std::string bt = cd->bType()->getText();
        for (auto* def : cd->constDef()) {
            std::vector<int> dims;
            for (auto* tn : def->INTEGER()) dims.push_back((int)std::stoll(tn->getText(), nullptr, 0));
            emitDef(bt, def->ID()->getText(), dims, def->constInitVal());
        }
    } else if (auto* vd = d->varDecl()) {
        std::string bt = vd->bType()->getText();
        for (auto* def : vd->varDef()) {
            std::vector<int> dims;
            for (auto* tn : def->INTEGER()) dims.push_back((int)std::stoll(tn->getText(), nullptr, 0));
            emitDef(bt, def->ID()->getText(), dims, def->constInitVal());
        }
    }
}

void Codegen::emitBlock(CACTParser::BlockContext* b, bool newScope) {
    if (newScope) emit("ENTER");
    for (auto* item : b->blockItem()) {
        if (item->decl()) emitDecl(item->decl());
        else if (item->stmt()) emitStmt(item->stmt());
    }
    if (newScope) emit("LEAVE");
}

void Codegen::emitStmt(CACTParser::StmtContext* s) {
    if (s->block()) { emitBlock(s->block(), true); return; }
    std::string first = firstTermText(s);
    if (first == "if") {
        std::string lelse = newLabel();
        std::string lend = newLabel();
        emitCond(s->cond());
        emit("JZ " + lelse);
        emitStmt(s->stmt(0));
        emit("JMP " + lend);
        emit("LABEL " + lelse);
        if (s->stmt().size() > 1) emitStmt(s->stmt(1));
        emit("LABEL " + lend);
    } else if (first == "while") {
        std::string lcond = newLabel();
        std::string lend = newLabel();
        breakLabels.push_back(lend);
        continueLabels.push_back(lcond);
        emit("LABEL " + lcond);
        emitCond(s->cond());
        emit("JZ " + lend);
        emitStmt(s->stmt(0));
        emit("JMP " + lcond);
        emit("LABEL " + lend);
        breakLabels.pop_back();
        continueLabels.pop_back();
    } else if (first == "return") {
        if (s->exp()) emitExp(s->exp());
        emit("RET");
    } else if (first == "break") {
        if (!breakLabels.empty()) emit("JMP " + breakLabels.back());
    } else if (first == "continue") {
        if (!continueLabels.empty()) emit("JMP " + continueLabels.back());
    } else if (s->lVal()) {
        emitLValAddr(s->lVal());
        emitExp(s->exp());
        emit("STORE");
    } else {
        if (s->exp()) emitExp(s->exp());
    }
}

void Codegen::emitCond(CACTParser::CondContext* c) { emitLOr(c->lOrExp()); }
void Codegen::emitExp(CACTParser::ExpContext* c) { emitAdd(c->addExp()); }

void Codegen::emitLOr(CACTParser::LOrExpContext* c) {
    auto parts = c->lAndExp();
    if (parts.size() == 1) { emitLAnd(parts[0]); return; }
    std::string lend = newLabel();
    for (size_t i = 0; i < parts.size(); ++i) {
        emitLAnd(parts[i]);
        if (i + 1 < parts.size()) {
            std::string lnext = newLabel();
            emit("JZ " + lnext);
            emit("PUSH bool true");
            emit("JMP " + lend);
            emit("LABEL " + lnext);
        }
    }
    emit("LABEL " + lend);
}

void Codegen::emitLAnd(CACTParser::LAndExpContext* c) {
    auto parts = c->eqExp();
    if (parts.size() == 1) { emitEq(parts[0]); return; }
    std::string lfalse = newLabel();
    std::string lend = newLabel();
    for (size_t i = 0; i < parts.size(); ++i) {
        emitEq(parts[i]);
        if (i + 1 < parts.size()) emit("JZ " + lfalse);
    }
    emit("JMP " + lend);
    emit("LABEL " + lfalse);
    emit("PUSH bool false");
    emit("LABEL " + lend);
}

void Codegen::emitEq(CACTParser::EqExpContext* c) {
    auto parts = c->relExp();
    emitRel(parts[0]);
    auto ops = terminalTexts(c);
    for (size_t i = 1; i < parts.size(); ++i) {
        emitRel(parts[i]);
        if (i - 1 < ops.size()) emit("OP " + binOpName(ops[i - 1]));
    }
}

void Codegen::emitRel(CACTParser::RelExpContext* c) {
    auto parts = c->addExp();
    emitAdd(parts[0]);
    auto ops = terminalTexts(c);
    for (size_t i = 1; i < parts.size(); ++i) {
        emitAdd(parts[i]);
        if (i - 1 < ops.size()) emit("OP " + binOpName(ops[i - 1]));
    }
}

void Codegen::emitAdd(CACTParser::AddExpContext* c) {
    auto parts = c->mulExp();
    emitMul(parts[0]);
    auto ops = terminalTexts(c);
    for (size_t i = 1; i < parts.size(); ++i) {
        emitMul(parts[i]);
        if (i - 1 < ops.size()) emit("OP " + binOpName(ops[i - 1]));
    }
}

void Codegen::emitMul(CACTParser::MulExpContext* c) {
    auto parts = c->unaryExp();
    emitUnary(parts[0]);
    auto ops = terminalTexts(c);
    for (size_t i = 1; i < parts.size(); ++i) {
        emitUnary(parts[i]);
        if (i - 1 < ops.size()) emit("OP " + binOpName(ops[i - 1]));
    }
}

void Codegen::emitUnary(CACTParser::UnaryExpContext* c) {
    if (c->primaryExp()) {
        emitPrimary(c->primaryExp());
        return;
    }
    std::string op = firstTermText(c);
    emitUnary(c->unaryExp());
    if (op == "+") emit("OP pos");
    else if (op == "-") emit("OP neg");
    else if (op == "!") emit("OP not");
}

void Codegen::emitPrimary(CACTParser::PrimaryExpContext* c) {
    if (c->exp()) { emitExp(c->exp()); return; }
    if (c->funcCall()) { emitFuncCall(c->funcCall()); return; }
    if (c->lVal()) { emitLValAddr(c->lVal()); emit("LOAD"); return; }
    if (c->INTEGER()) { emitLiteralText(c->INTEGER()->getText(), BaseType::INT); return; }
    if (c->FLOAT_LITERAL()) {
        std::string s = c->FLOAT_LITERAL()->getText();
        bool isF = !s.empty() && (s.back() == 'f' || s.back() == 'F');
        emitLiteralText(s, isF ? BaseType::FLOAT : BaseType::DOUBLE);
        return;
    }
    if (c->CHAR_LITERAL()) { emitLiteralText(c->CHAR_LITERAL()->getText(), BaseType::CHAR); return; }
    std::string s = c->getText();
    if (s == "true" || s == "false") { emitLiteralText(s, BaseType::BOOL); return; }
}

void Codegen::emitLValAddr(CACTParser::LValContext* c) {
    emit("ADDR " + c->ID()->getText());
    for (auto* e : c->exp()) {
        emitExp(e);
        emit("INDEX");
    }
}

void Codegen::emitFuncCall(CACTParser::FuncCallContext* c) {
    std::string name = c->ID()->getText();
    auto args = c->exp();
    std::vector<SType> params;
    auto it = sem.funcs.find(name);
    if (it != sem.funcs.end()) params = it->second.params;
    for (size_t i = 0; i < args.size(); ++i) {
        bool isArrayParam = i < params.size() && params[i].isArray();
        if (isArrayParam) {
            auto* lv = extractLVal(args[i]);
            if (lv) emitLValAddr(lv);
            else emitExp(args[i]);
        } else {
            emitExp(args[i]);
        }
    }
    emit("CALL " + name + " " + std::to_string(args.size()));
}

std::string Codegen::generate(CACTParser::CompUnitContext* root) {
    out.str("");
    labelCounter = 0;
    std::vector<CACTParser::DeclContext*> globals;
    for (auto* ch : root->children) {
        if (auto* d = dynamic_cast<CACTParser::DeclContext*>(ch)) globals.push_back(d);
    }
    for (auto* d : globals) {
        if (auto* cd = d->constDecl()) {
            std::string bt = cd->bType()->getText();
            for (auto* def : cd->constDef()) {
                std::vector<int> dims;
                for (auto* tn : def->INTEGER()) dims.push_back((int)std::stoll(tn->getText(), nullptr, 0));
                out << ".global " << bt << ":" << def->ID()->getText() << dimsSuffix(dims) << "\n";
            }
        } else if (auto* vd = d->varDecl()) {
            std::string bt = vd->bType()->getText();
            for (auto* def : vd->varDef()) {
                std::vector<int> dims;
                for (auto* tn : def->INTEGER()) dims.push_back((int)std::stoll(tn->getText(), nullptr, 0));
                out << ".global " << bt << ":" << def->ID()->getText() << dimsSuffix(dims) << "\n";
            }
        }
    }

    out << ".func __global_init void 0\n";
    emit("ENTER");
    for (auto* d : globals) {
        if (auto* cd = d->constDecl()) {
            std::string bt = cd->bType()->getText();
            for (auto* def : cd->constDef()) {
                std::vector<int> dims;
                for (auto* tn : def->INTEGER()) dims.push_back((int)std::stoll(tn->getText(), nullptr, 0));
                if (def->constInitVal()) {
                    if (dims.empty()) {
                        emit("ADDR " + def->ID()->getText());
                        emitInitLiteral(def->constInitVal());
                        emit("STORE");
                    } else {
                        emitInitStores(def->ID()->getText(), dims, def->constInitVal(), {});
                    }
                }
            }
        } else if (auto* vd = d->varDecl()) {
            std::string bt = vd->bType()->getText();
            for (auto* def : vd->varDef()) {
                std::vector<int> dims;
                for (auto* tn : def->INTEGER()) dims.push_back((int)std::stoll(tn->getText(), nullptr, 0));
                if (def->constInitVal()) {
                    if (dims.empty()) {
                        emit("ADDR " + def->ID()->getText());
                        emitInitLiteral(def->constInitVal());
                        emit("STORE");
                    } else {
                        emitInitStores(def->ID()->getText(), dims, def->constInitVal(), {});
                    }
                }
            }
        }
    }
    emit("LEAVE");
    emit("RET");
    out << ".end\n";

    for (auto* ch : root->children) {
        auto* fd = dynamic_cast<CACTParser::FuncDefContext*>(ch);
        if (!fd) continue;
        std::string ret = fd->funcType()->getText();
        auto params = fd->funcFParam();
        out << ".func " << fd->ID()->getText() << " " << ret << " " << params.size();
        for (auto* p : params) {
            std::vector<int> dims;
            std::string txt = p->getText();
            int nb = 0;
            for (char c : txt) if (c == '[') nb++;
            if (nb > 0) {
                if ((int)p->INTEGER().size() < nb) dims.push_back(0);
                for (auto* tn : p->INTEGER()) dims.push_back((int)std::stoll(tn->getText(), nullptr, 0));
            }
            out << " " << p->bType()->getText() << ":" << p->ID()->getText() << dimsSuffix(dims);
        }
        out << "\n";
        emitBlock(fd->block(), true);
        out << ".end\n";
    }
    return out.str();
}
