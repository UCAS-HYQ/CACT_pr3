#include "rvgen.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace std;

namespace {

enum Kind { K_INT, K_FLOAT, K_DOUBLE, K_BOOL, K_CHAR, K_VOID, K_ADDR, K_ERR };

Kind kindOf(const string& s) {
    if (s == "int") return K_INT;
    if (s == "float") return K_FLOAT;
    if (s == "double") return K_DOUBLE;
    if (s == "bool") return K_BOOL;
    if (s == "char") return K_CHAR;
    if (s == "void") return K_VOID;
    return K_ERR;
}

const char* kindName(Kind k) {
    switch (k) {
        case K_INT: return "int";
        case K_FLOAT: return "float";
        case K_DOUBLE: return "double";
        case K_BOOL: return "bool";
        case K_CHAR: return "char";
        case K_VOID: return "void";
        default: return "err";
    }
}

int elemSize(Kind k) {
    switch (k) {
        case K_DOUBLE: return 8;
        case K_CHAR: case K_BOOL: return 1;
        default: return 4;
    }
}

int alignUp(int x, int a) {
    if (a <= 1) return x;
    return (x + a - 1) / a * a;
}

string trim(const string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

vector<string> splitWs(const string& s) {
    vector<string> r;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && isspace((unsigned char)s[i])) i++;
        size_t j = i;
        while (j < s.size() && !isspace((unsigned char)s[j])) j++;
        if (j > i) r.push_back(s.substr(i, j - i));
        i = j;
    }
    return r;
}

struct Type {
    Kind k = K_ERR;
    Kind base = K_ERR;
    vector<int> dims;
};

Type scalarT(Kind k) { Type t; t.k = k; return t; }

struct Instr {
    string op;
    vector<string> args;
    string text() const {
        string s = op;
        for (auto& a : args) s += " " + a;
        return s;
    }
};

struct Param {
    Kind base = K_ERR;
    string name;
    vector<int> dims;
};

struct Func {
    string name;
    Kind ret = K_VOID;
    vector<Param> params;
    vector<Instr> code;
};

struct Global {
    Kind base = K_ERR;
    string name;
    vector<int> dims;
};

struct Prog {
    vector<Global> globals;
    vector<Func> funcs;
};

string dimsText(const vector<int>& dims) {
    string s;
    for (int d : dims) s += "[" + to_string(d) + "]";
    return s;
}

void parseNameDims(const string& spec, string& name, vector<int>& dims) {
    size_t b = spec.find('[');
    if (b == string::npos) {
        name = spec;
        return;
    }
    name = spec.substr(0, b);
    size_t p = b;
    while (p < spec.size() && spec[p] == '[') {
        size_t e = spec.find(']', p);
        if (e == string::npos) break;
        dims.push_back(atoi(spec.substr(p + 1, e - p - 1).c_str()));
        p = e + 1;
    }
}

bool parseSpec(const string& spec, Kind& base, string& name, vector<int>& dims) {
    size_t c = spec.find(':');
    if (c == string::npos) return false;
    base = kindOf(spec.substr(0, c));
    if (base == K_ERR) return false;
    parseNameDims(spec.substr(c + 1), name, dims);
    return true;
}

Prog parseIR(const string& ir) {
    Prog p;
    istringstream in(ir);
    string line;
    Func* cur = nullptr;
    while (getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        string s = trim(line);
        if (s.empty()) continue;
        if (s.rfind(".global ", 0) == 0) {
            string rest = trim(s.substr(8));
            Global g;
            if (parseSpec(rest, g.base, g.name, g.dims)) p.globals.push_back(g);
            continue;
        }
        if (s.rfind(".func ", 0) == 0) {
            auto tk = splitWs(s);
            Func f;
            if (tk.size() >= 4) {
                f.name = tk[1];
                f.ret = kindOf(tk[2]);
                for (size_t k = 4; k < tk.size(); ++k) {
                    Param pa;
                    if (parseSpec(tk[k], pa.base, pa.name, pa.dims)) f.params.push_back(pa);
                }
            }
            p.funcs.push_back(f);
            cur = &p.funcs.back();
            continue;
        }
        if (s == ".end") {
            cur = nullptr;
            continue;
        }
        if (cur) {
            auto tk = splitWs(s);
            Instr ins;
            ins.op = tk[0];
            for (size_t k = 1; k < tk.size(); ++k) ins.args.push_back(tk[k]);
            cur->code.push_back(ins);
        }
    }
    return p;
}

string serializeIR(const Prog& p) {
    ostringstream o;
    for (auto& g : p.globals) {
        o << ".global " << kindName(g.base) << ":" << g.name << dimsText(g.dims) << "\n";
    }
    for (auto& f : p.funcs) {
        o << ".func " << f.name << " " << kindName(f.ret) << " " << f.params.size();
        for (auto& pa : f.params) {
            o << " " << kindName(pa.base) << ":" << pa.name << dimsText(pa.dims);
        }
        o << "\n";
        for (auto& ins : f.code) o << "  " << ins.text() << "\n";
        o << ".end\n";
    }
    return o.str();
}

// ---------------------------------------------------------------- optimizer

struct Lit {
    Kind k = K_ERR;
    long long i = 0;
    double f = 0;
};

bool parsePush(const Instr& in, Lit& l) {
    if (in.op != "PUSH" || in.args.size() < 2) return false;
    l.k = kindOf(in.args[0]);
    const string& v = in.args[1];
    if (l.k == K_INT || l.k == K_CHAR) {
        char* e = nullptr;
        l.i = strtoll(v.c_str(), &e, 0);
        return e && *e == 0;
    }
    if (l.k == K_BOOL) {
        l.i = (v == "true" || v == "1") ? 1 : 0;
        return true;
    }
    if (l.k == K_FLOAT || l.k == K_DOUBLE) {
        char* e = nullptr;
        l.f = strtod(v.c_str(), &e);
        return e && *e == 0;
    }
    return false;
}

string fmtG(double x, bool isFloat) {
    char b[64];
    snprintf(b, sizeof(b), isFloat ? "%.9g" : "%.17g", x);
    return string(b);
}

Instr mkPushInt(Kind k, long long v) {
    Instr r;
    r.op = "PUSH";
    r.args = {kindName(k), to_string(v)};
    return r;
}

Instr mkPushFloat(Kind k, double v) {
    Instr r;
    r.op = "PUSH";
    string s;
    if (k == K_FLOAT) s = fmtG((double)(float)v, true);
    else s = fmtG(v, false);
    r.args = {kindName(k), s};
    return r;
}

Instr mkPushBool(bool b) {
    Instr r;
    r.op = "PUSH";
    r.args = {"bool", b ? "true" : "false"};
    return r;
}

Instr mkPushFromLit(const Lit& x) {
    if (x.k == K_BOOL) return mkPushBool(x.i != 0);
    if (x.k == K_FLOAT || x.k == K_DOUBLE) return mkPushFloat(x.k, x.f);
    return mkPushInt(x.k, x.i);
}

bool foldBinary(const Lit& x, const Lit& y, const string& op, Instr& out) {
    if (x.k != y.k) return false;
    Kind k = x.k;
    if (k == K_INT) {
        int32_t a = (int32_t)x.i, b = (int32_t)y.i;
        if (op == "add") { out = mkPushInt(k, (long long)(int32_t)((uint32_t)a + (uint32_t)b)); return true; }
        if (op == "sub") { out = mkPushInt(k, (long long)(int32_t)((uint32_t)a - (uint32_t)b)); return true; }
        if (op == "mul") { out = mkPushInt(k, (long long)(int32_t)((uint32_t)a * (uint32_t)b)); return true; }
        if (op == "div") {
            if (b == 0 || (a == INT32_MIN && b == -1)) return false;
            out = mkPushInt(k, (long long)(a / b));
            return true;
        }
        if (op == "mod") {
            if (b == 0 || (a == INT32_MIN && b == -1)) return false;
            out = mkPushInt(k, (long long)(a % b));
            return true;
        }
        if (op == "eq") { out = mkPushBool(a == b); return true; }
        if (op == "ne") { out = mkPushBool(a != b); return true; }
        if (op == "lt") { out = mkPushBool(a < b); return true; }
        if (op == "gt") { out = mkPushBool(a > b); return true; }
        if (op == "le") { out = mkPushBool(a <= b); return true; }
        if (op == "ge") { out = mkPushBool(a >= b); return true; }
        return false;
    }
    if (k == K_BOOL) {
        bool a = x.i != 0, b = y.i != 0;
        if (op == "and") { out = mkPushBool(a && b); return true; }
        if (op == "or") { out = mkPushBool(a || b); return true; }
        if (op == "eq") { out = mkPushBool(a == b); return true; }
        if (op == "ne") { out = mkPushBool(a != b); return true; }
        return false;
    }
    if (k == K_FLOAT) {
        float a = (float)x.f, b = (float)y.f;
        if (std::isnan(a) || std::isnan(b)) return false;
        if (op == "add" || op == "sub" || op == "mul" || op == "div") {
            float r = 0;
            if (op == "add") r = a + b;
            else if (op == "sub") r = a - b;
            else if (op == "mul") r = a * b;
            else r = a / b;
            if (!std::isfinite(r)) return false;
            out = mkPushFloat(k, r);
            return true;
        }
        if (op == "eq") { out = mkPushBool(a == b); return true; }
        if (op == "ne") { out = mkPushBool(a != b); return true; }
        if (op == "lt") { out = mkPushBool(a < b); return true; }
        if (op == "gt") { out = mkPushBool(a > b); return true; }
        if (op == "le") { out = mkPushBool(a <= b); return true; }
        if (op == "ge") { out = mkPushBool(a >= b); return true; }
        return false;
    }
    if (k == K_DOUBLE) {
        double a = x.f, b = y.f;
        if (std::isnan(a) || std::isnan(b)) return false;
        if (op == "add" || op == "sub" || op == "mul" || op == "div") {
            double r = 0;
            if (op == "add") r = a + b;
            else if (op == "sub") r = a - b;
            else if (op == "mul") r = a * b;
            else r = a / b;
            if (!std::isfinite(r)) return false;
            out = mkPushFloat(k, r);
            return true;
        }
        if (op == "eq") { out = mkPushBool(a == b); return true; }
        if (op == "ne") { out = mkPushBool(a != b); return true; }
        if (op == "lt") { out = mkPushBool(a < b); return true; }
        if (op == "gt") { out = mkPushBool(a > b); return true; }
        if (op == "le") { out = mkPushBool(a <= b); return true; }
        if (op == "ge") { out = mkPushBool(a >= b); return true; }
        return false;
    }
    return false;
}

bool foldUnary(const Lit& x, const string& op, Instr& out) {
    if (op == "pos") {
        out = mkPushFromLit(x);
        return true;
    }
    if (op == "not") {
        if (x.k == K_BOOL) { out = mkPushBool(!(x.i != 0)); return true; }
        return false;
    }
    if (op == "neg") {
        if (x.k == K_INT) {
            int32_t a = (int32_t)x.i;
            if (a == INT32_MIN) return false;
            out = mkPushInt(K_INT, (long long)(-a));
            return true;
        }
        if (x.k == K_FLOAT) { out = mkPushFloat(K_FLOAT, -(double)(float)x.f); return true; }
        if (x.k == K_DOUBLE) { out = mkPushFloat(K_DOUBLE, -x.f); return true; }
    }
    return false;
}

bool foldPass(vector<Instr>& code) {
    bool ch = false;
    for (int i = 0; i + 2 < (int)code.size(); ) {
        if (code[i].op == "PUSH" && code[i + 1].op == "PUSH" && code[i + 2].op == "OP") {
            Lit x, y;
            if (parsePush(code[i], x) && parsePush(code[i + 1], y)) {
                Instr out;
                if (foldBinary(x, y, code[i + 2].args[0], out)) {
                    code.erase(code.begin() + i, code.begin() + i + 3);
                    code.insert(code.begin() + i, out);
                    ch = true;
                    continue;
                }
            }
        }
        i++;
    }
    for (int i = 0; i + 1 < (int)code.size(); ) {
        if (code[i].op == "PUSH" && code[i + 1].op == "OP") {
            const string& op = code[i + 1].args[0];
            if (op == "pos" || op == "neg" || op == "not") {
                Lit x;
                if (parsePush(code[i], x)) {
                    Instr out;
                    if (foldUnary(x, op, out)) {
                        code.erase(code.begin() + i, code.begin() + i + 2);
                        code.insert(code.begin() + i, out);
                        ch = true;
                        continue;
                    }
                }
            }
        }
        i++;
    }
    return ch;
}

bool algebraicPass(vector<Instr>& code) {
    bool ch = false;
    for (int i = 0; i + 1 < (int)code.size(); ) {
        if (code[i].op == "PUSH" && code[i + 1].op == "OP") {
            string op = code[i + 1].args[0];
            if (op == "pos") {
                code.erase(code.begin() + i + 1);
                ch = true;
                continue;
            }
            Lit l;
            if (parsePush(code[i], l)) {
                bool remove = false;
                if (l.k == K_INT) {
                    if ((op == "add" || op == "sub") && l.i == 0) remove = true;
                    if (op == "mul" && l.i == 1) remove = true;
                }
                if (l.k == K_BOOL) {
                    if (op == "and" && l.i == 1) remove = true;
                    if (op == "or" && l.i == 0) remove = true;
                }
                if (remove) {
                    code.erase(code.begin() + i, code.begin() + i + 2);
                    ch = true;
                    if (i > 0) i--;
                    continue;
                }
            }
        }
        i++;
    }
    return ch;
}

bool controlFlowPass(vector<Instr>& code) {
    bool ch = false;
    map<string, string> nextJump;
    for (int i = 0; i + 1 < (int)code.size(); ++i) {
        if (code[i].op == "LABEL" && code[i + 1].op == "JMP") {
            nextJump[code[i].args[0]] = code[i + 1].args[0];
        }
    }
    if (!nextJump.empty()) {
        auto follow = [&](string t) {
            int guard = 0;
            while (nextJump.count(t) && guard < 1000) {
                string nt = nextJump[t];
                if (nt == t) break;
                t = nt;
                guard++;
            }
            return t;
        };
        for (auto& in : code) {
            if ((in.op == "JMP" || in.op == "JZ") && in.args.size() == 1) {
                string t = follow(in.args[0]);
                if (t != in.args[0]) {
                    in.args[0] = t;
                    ch = true;
                }
            }
        }
    }
    for (int i = 0; i < (int)code.size(); ) {
        if (code[i].op == "JMP") {
            const string& tgt = code[i].args[0];
            bool nextIs = false;
            for (int j = i + 1; j < (int)code.size(); ++j) {
                if (code[j].op == "LABEL") {
                    if (code[j].args[0] == tgt) { nextIs = true; break; }
                    continue;
                }
                break;
            }
            if (nextIs) {
                code.erase(code.begin() + i);
                ch = true;
                continue;
            }
        }
        i++;
    }
    bool dead = false;
    for (int i = 0; i < (int)code.size(); ) {
        if (code[i].op == "JMP" || code[i].op == "RET") { dead = true; i++; continue; }
        if (code[i].op == "LABEL") { dead = false; i++; continue; }
        if (dead) {
            if (code[i].op == "ENTER" || code[i].op == "LEAVE" || code[i].op == "DECL") { i++; continue; }
            code.erase(code.begin() + i);
            ch = true;
            continue;
        }
        i++;
    }
    set<string> used;
    for (auto& in : code) {
        if ((in.op == "JMP" || in.op == "JZ") && in.args.size() == 1) used.insert(in.args[0]);
    }
    for (int i = 0; i < (int)code.size(); ) {
        if (code[i].op == "LABEL" && !used.count(code[i].args[0])) {
            code.erase(code.begin() + i);
            ch = true;
            continue;
        }
        i++;
    }
    return ch;
}

// ---------------------------------------------------------------- code gen

struct Var {
    Kind base = K_ERR;
    vector<int> dims;
    bool isGlobal = false;
    bool isArrayParam = false;
    int offset = 0;
    string label;
    int size = 0;
};

string sanitize(const string& s) {
    string r;
    for (char c : s) {
        if (isalnum((unsigned char)c) || c == '_') r += c;
        else r += '_';
    }
    if (r.empty()) r = "x";
    return r;
}

string hex64(uint64_t v) {
    char b[32];
    snprintf(b, sizeof(b), "0x%llx", (unsigned long long)v);
    return string(b);
}

Kind builtinRet(const string& n) {
    if (n == "print_int" || n == "print_float" || n == "print_double" || n == "print_bool") return K_VOID;
    if (n == "get_int") return K_INT;
    if (n == "get_float") return K_FLOAT;
    if (n == "get_double") return K_DOUBLE;
    return K_ERR;
}

struct FuncGen {
    const Func& f;
    const map<string, Var*>& gmap;
    const map<string, Kind>& fret;
    deque<unique_ptr<Var>> pool;
    vector<Var*> paramVars;
    vector<Var*> resolved;
    vector<map<string, Var*>> scopes;
    vector<Type> st;
    int curLocal = 0;
    int maxDepth = 0;
    int vstackBase = 0;
    int F = 0;
    int tmpCounter = 0;
    string fn;

    FuncGen(const Func& fn_, const map<string, Var*>& g, const map<string, Kind>& r)
        : f(fn_), gmap(g), fret(r) {
        fn = sanitize(f.name);
    }

    Kind retKind(const string& n) const {
        auto it = fret.find(n);
        if (it != fret.end()) return it->second;
        return builtinRet(n);
    }

    Var* makeVar(Kind base, const vector<int>& dims) {
        auto v = make_unique<Var>();
        v->base = base;
        v->dims = dims;
        long long cnt = 1;
        for (int d : dims) cnt *= (d > 0 ? d : 1);
        v->size = (int)(cnt * elemSize(base));
        if (v->size <= 0) v->size = elemSize(base);
        Var* p = v.get();
        pool.push_back(move(v));
        return p;
    }

    Var* lookup(const string& name) {
        for (int i = (int)scopes.size() - 1; i >= 0; --i) {
            auto it = scopes[i].find(name);
            if (it != scopes[i].end()) return it->second;
        }
        auto it = gmap.find(name);
        if (it != gmap.end()) return it->second;
        return nullptr;
    }

    void pushT(const Type& t) {
        st.push_back(t);
        if ((int)st.size() > maxDepth) maxDepth = (int)st.size();
    }
    Type popT() {
        if (st.empty()) return scalarT(K_ERR);
        Type t = st.back();
        st.pop_back();
        return t;
    }

    void analyzeOp(const string& op) {
        if (op == "pos" || op == "neg") {
            Type a = popT();
            pushT(a);
        } else if (op == "not") {
            popT();
            pushT(scalarT(K_BOOL));
        } else {
            Type b = popT();
            Type a = popT();
            (void)b;
            if (op == "eq" || op == "ne" || op == "lt" || op == "gt" || op == "le" || op == "ge"
                || op == "and" || op == "or") {
                pushT(scalarT(K_BOOL));
            } else {
                pushT(a);
            }
        }
    }

    void analyze() {
        scopes.clear();
        st.clear();
        curLocal = 0;
        maxDepth = 0;
        scopes.push_back({});
        for (auto& p : f.params) {
            Var* v = makeVar(p.base, p.dims);
            if (!p.dims.empty()) {
                v->isArrayParam = true;
                v->size = 8;
                curLocal = alignUp(curLocal, 8);
                v->offset = curLocal;
                curLocal += 8;
            } else {
                int es = elemSize(p.base);
                curLocal = alignUp(curLocal, min(es, 8));
                v->offset = curLocal;
                v->size = es;
                curLocal += es;
            }
            paramVars.push_back(v);
            scopes.back()[p.name] = v;
        }
        resolved.assign(f.code.size(), nullptr);
        for (size_t i = 0; i < f.code.size(); ++i) {
            const Instr& in = f.code[i];
            if (in.op == "ENTER") {
                scopes.push_back({});
            } else if (in.op == "LEAVE") {
                if (scopes.size() > 1) scopes.pop_back();
            } else if (in.op == "DECL") {
                Kind b = kindOf(in.args[0]);
                string nm;
                vector<int> dims;
                parseNameDims(in.args[1], nm, dims);
                Var* v = makeVar(b, dims);
                int es = elemSize(b);
                int al = min(es, 8);
                curLocal = alignUp(curLocal, al);
                v->offset = curLocal;
                curLocal += v->size;
                scopes.back()[nm] = v;
                resolved[i] = v;
            } else if (in.op == "PUSH") {
                pushT(scalarT(kindOf(in.args[0])));
            } else if (in.op == "ADDR") {
                Var* v = lookup(in.args[0]);
                resolved[i] = v;
                Type t;
                t.k = K_ADDR;
                if (v) { t.base = v->base; t.dims = v->dims; }
                pushT(t);
            } else if (in.op == "INDEX") {
                popT();
                Type a = popT();
                if (!a.dims.empty()) a.dims.erase(a.dims.begin());
                a.k = K_ADDR;
                pushT(a);
            } else if (in.op == "LOAD") {
                Type a = popT();
                pushT(scalarT(a.base));
            } else if (in.op == "STORE") {
                popT();
                popT();
            } else if (in.op == "OP") {
                analyzeOp(in.args[0]);
            } else if (in.op == "JZ") {
                popT();
            } else if (in.op == "CALL") {
                int argc = atoi(in.args[1].c_str());
                for (int k = 0; k < argc; ++k) popT();
                Kind r = retKind(in.args[0]);
                if (r != K_VOID) pushT(scalarT(r));
            } else if (in.op == "RET") {
                if (f.ret != K_VOID) popT();
            }
        }
        vstackBase = alignUp(curLocal, 8);
        F = alignUp(16 + vstackBase + 8 * maxDepth, 16);
    }

    int slotOff(int idx) const { return vstackBase + 8 * idx; }

    static void L(ostringstream& o, const string& s) { o << "  " << s << "\n"; }

    void mem(ostringstream& o, const string& op, const string& rd, int off, const string& base) {
        if (off >= -2048 && off <= 2047) {
            o << "  " << op << " " << rd << ", " << off << "(" << base << ")\n";
        } else {
            o << "  li t6, " << off << "\n";
            o << "  add t6, t6, " << base << "\n";
            o << "  " << op << " " << rd << ", 0(t6)\n";
        }
    }

    void laS0(ostringstream& o, const string& reg, int off) {
        if (off >= -2048 && off <= 2047) {
            L(o, "addi " + reg + ", s0, " + to_string(off));
        } else {
            L(o, "li " + reg + ", " + to_string(off));
            L(o, "add " + reg + ", s0, " + reg);
        }
    }

    void spAdd(ostringstream& o, int delta) {
        if (delta >= -2048 && delta <= 2047) {
            L(o, "addi sp, sp, " + to_string(delta));
        } else {
            L(o, "li t6, " + to_string(delta));
            L(o, "add sp, sp, t6");
        }
    }

    void emitZero(ostringstream& o, int off, int size) {
        if (size <= 0) return;
        if (size <= 16) {
            int p = off, rem = size;
            while (rem >= 8) { mem(o, "sd", "zero", p, "s0"); p += 8; rem -= 8; }
            while (rem > 0) { mem(o, "sb", "zero", p, "s0"); p++; rem--; }
            return;
        }
        int n8 = size / 8, rem = size % 8;
        int lab = tmpCounter++;
        if (n8 > 0) {
            laS0(o, "t0", off);
            L(o, "li t1, " + to_string(n8));
            string l = ".L_" + fn + "_zi" + to_string(lab);
            o << l << ":\n";
            L(o, "sd zero, 0(t0)");
            L(o, "addi t0, t0, 8");
            L(o, "addi t1, t1, -1");
            L(o, "bnez t1, " + l);
        }
        if (rem > 0) {
            laS0(o, "t0", off + n8 * 8);
            L(o, "li t1, " + to_string(rem));
            string l = ".L_" + fn + "_zb" + to_string(lab);
            o << l << ":\n";
            L(o, "sb zero, 0(t0)");
            L(o, "addi t0, t0, 1");
            L(o, "addi t1, t1, -1");
            L(o, "bnez t1, " + l);
        }
    }

    void emit(ostringstream& o) {
        analyze();

        o << "\n.text\n.align 1\n";
        o << ".globl cact_f_" << f.name << "\n";
        o << ".type cact_f_" << f.name << ", @function\n";
        o << "cact_f_" << f.name << ":\n";
        spAdd(o, -F);
        mem(o, "sd", "ra", F - 8, "sp");
        mem(o, "sd", "s0", F - 16, "sp");
        L(o, "mv s0, sp");

        {
            int ir = 0, fr = 0, stk = 0;
            for (size_t k = 0; k < f.params.size(); ++k) {
                Var* v = paramVars[k];
                Kind b = f.params[k].base;
                int off = v->offset;
                if (v->isArrayParam) {
                    if (ir < 8) {
                        mem(o, "sd", "a" + to_string(ir), off, "s0");
                        ir++;
                    } else {
                        int soff = F + 8 * stk++;
                        mem(o, "ld", "t1", soff, "s0");
                        mem(o, "sd", "t1", off, "s0");
                    }
                } else if (b == K_FLOAT) {
                    if (fr < 8) {
                        mem(o, "fsw", "fa" + to_string(fr), off, "s0");
                        fr++;
                    } else {
                        int soff = F + 8 * stk++;
                        mem(o, "flw", "ft0", soff, "s0");
                        mem(o, "fsw", "ft0", off, "s0");
                    }
                } else if (b == K_DOUBLE) {
                    if (fr < 8) {
                        mem(o, "fsd", "fa" + to_string(fr), off, "s0");
                        fr++;
                    } else {
                        int soff = F + 8 * stk++;
                        mem(o, "fld", "ft0", soff, "s0");
                        mem(o, "fsd", "ft0", off, "s0");
                    }
                } else {
                    string reg = "a" + to_string(ir);
                    if (ir < 8) {
                        ir++;
                    } else {
                        int soff = F + 8 * stk++;
                        mem(o, "ld", "t1", soff, "s0");
                        reg = "t1";
                    }
                    if (b == K_CHAR || b == K_BOOL) mem(o, "sb", reg, off, "s0");
                    else mem(o, "sw", reg, off, "s0");
                }
            }
        }

        for (size_t i = 0; i < f.code.size(); ++i) {
            const Instr& in = f.code[i];
            if (in.op == "ENTER" || in.op == "LEAVE") {
                continue;
            } else if (in.op == "LABEL") {
                o << ".L_" << fn << "_" << sanitize(in.args[0]) << ":\n";
            } else if (in.op == "DECL") {
                Var* v = resolved[i];
                if (v) emitZero(o, v->offset, v->size);
            } else if (in.op == "PUSH") {
                Lit lit;
                parsePush(in, lit);
                int idx = (int)st.size();
                int off = slotOff(idx);
                if (lit.k == K_INT || lit.k == K_CHAR || lit.k == K_BOOL) {
                    L(o, "li t0, " + to_string(lit.i));
                    mem(o, "sd", "t0", off, "s0");
                } else if (lit.k == K_FLOAT) {
                    float fv = (float)lit.f;
                    uint32_t bits;
                    memcpy(&bits, &fv, 4);
                    L(o, "li t0, " + to_string((unsigned long long)bits));
                    mem(o, "sw", "t0", off, "s0");
                } else if (lit.k == K_DOUBLE) {
                    uint64_t bits;
                    memcpy(&bits, &lit.f, 8);
                    L(o, "li t0, " + hex64(bits));
                    mem(o, "sd", "t0", off, "s0");
                }
                pushT(scalarT(lit.k));
            } else if (in.op == "ADDR") {
                Var* v = resolved[i];
                if (v) {
                    if (v->isGlobal) L(o, "la t0, cact_g_" + v->label);
                    else if (v->isArrayParam) mem(o, "ld", "t0", v->offset, "s0");
                    else laS0(o, "t0", v->offset);
                }
                mem(o, "sd", "t0", slotOff((int)st.size()), "s0");
                Type t;
                t.k = K_ADDR;
                if (v) { t.base = v->base; t.dims = v->dims; }
                pushT(t);
            } else if (in.op == "INDEX") {
                popT();
                Type a = popT();
                int idx = (int)st.size();
                vector<int> rest;
                if (!a.dims.empty()) rest.assign(a.dims.begin() + 1, a.dims.end());
                long long stride = elemSize(a.base);
                for (int d : rest) stride *= (d > 0 ? d : 1);
                mem(o, "ld", "t0", slotOff(idx), "s0");
                mem(o, "ld", "t1", slotOff(idx + 1), "s0");
                L(o, "li t2, " + to_string(stride));
                L(o, "mul t1, t1, t2");
                L(o, "add t0, t0, t1");
                mem(o, "sd", "t0", slotOff(idx), "s0");
                a.dims = rest;
                a.k = K_ADDR;
                pushT(a);
            } else if (in.op == "LOAD") {
                Type a = popT();
                int idx = (int)st.size();
                mem(o, "ld", "t0", slotOff(idx), "s0");
                if (a.base == K_INT) {
                    mem(o, "lw", "t1", 0, "t0");
                    mem(o, "sd", "t1", slotOff(idx), "s0");
                } else if (a.base == K_CHAR || a.base == K_BOOL) {
                    mem(o, "lbu", "t1", 0, "t0");
                    mem(o, "sd", "t1", slotOff(idx), "s0");
                } else if (a.base == K_FLOAT) {
                    mem(o, "flw", "ft0", 0, "t0");
                    mem(o, "fsw", "ft0", slotOff(idx), "s0");
                } else if (a.base == K_DOUBLE) {
                    mem(o, "fld", "ft0", 0, "t0");
                    mem(o, "fsd", "ft0", slotOff(idx), "s0");
                }
                pushT(scalarT(a.base));
            } else if (in.op == "STORE") {
                Type v = popT();
                popT();
                int idx = (int)st.size();
                mem(o, "ld", "t0", slotOff(idx), "s0");
                if (v.k == K_INT) {
                    mem(o, "ld", "t1", slotOff(idx + 1), "s0");
                    mem(o, "sw", "t1", 0, "t0");
                } else if (v.k == K_CHAR || v.k == K_BOOL) {
                    mem(o, "ld", "t1", slotOff(idx + 1), "s0");
                    mem(o, "sb", "t1", 0, "t0");
                } else if (v.k == K_FLOAT) {
                    mem(o, "flw", "ft0", slotOff(idx + 1), "s0");
                    mem(o, "fsw", "ft0", 0, "t0");
                } else if (v.k == K_DOUBLE) {
                    mem(o, "fld", "ft0", slotOff(idx + 1), "s0");
                    mem(o, "fsd", "ft0", 0, "t0");
                }
            } else if (in.op == "OP") {
                const string& op = in.args[0];
                if (op == "pos") {
                    // identity
                } else if (op == "neg") {
                    Type t = popT();
                    int idx = (int)st.size();
                    if (t.k == K_INT) {
                        mem(o, "ld", "t1", slotOff(idx), "s0");
                        L(o, "negw t1, t1");
                        mem(o, "sd", "t1", slotOff(idx), "s0");
                    } else if (t.k == K_FLOAT) {
                        mem(o, "flw", "ft0", slotOff(idx), "s0");
                        L(o, "fneg.s ft0, ft0");
                        mem(o, "fsw", "ft0", slotOff(idx), "s0");
                    } else if (t.k == K_DOUBLE) {
                        mem(o, "fld", "ft0", slotOff(idx), "s0");
                        L(o, "fneg.d ft0, ft0");
                        mem(o, "fsd", "ft0", slotOff(idx), "s0");
                    }
                    pushT(t);
                } else if (op == "not") {
                    popT();
                    int idx = (int)st.size();
                    mem(o, "ld", "t1", slotOff(idx), "s0");
                    L(o, "seqz t1, t1");
                    mem(o, "sd", "t1", slotOff(idx), "s0");
                    pushT(scalarT(K_BOOL));
                } else {
                    Type y = popT();
                    Type x = popT();
                    (void)y;
                    int idx = (int)st.size();
                    int so = slotOff(idx), to = slotOff(idx + 1);
                    if (x.k == K_INT || x.k == K_CHAR) {
                        mem(o, "ld", "t0", so, "s0");
                        mem(o, "ld", "t1", to, "s0");
                        if (op == "add") L(o, "addw t2, t0, t1");
                        else if (op == "sub") L(o, "subw t2, t0, t1");
                        else if (op == "mul") L(o, "mulw t2, t0, t1");
                        else if (op == "div") L(o, "divw t2, t0, t1");
                        else if (op == "mod") L(o, "remw t2, t0, t1");
                        else if (op == "lt") L(o, "slt t2, t0, t1");
                        else if (op == "gt") L(o, "slt t2, t1, t0");
                        else if (op == "le") { L(o, "slt t2, t1, t0"); L(o, "xori t2, t2, 1"); }
                        else if (op == "ge") { L(o, "slt t2, t0, t1"); L(o, "xori t2, t2, 1"); }
                        else if (op == "eq") { L(o, "xor t2, t0, t1"); L(o, "seqz t2, t2"); }
                        else if (op == "ne") { L(o, "xor t2, t0, t1"); L(o, "snez t2, t2"); }
                        else { L(o, "addw t2, t0, t1"); }
                        mem(o, "sd", "t2", so, "s0");
                        if (op == "eq" || op == "ne" || op == "lt" || op == "gt" || op == "le" || op == "ge")
                            pushT(scalarT(K_BOOL));
                        else pushT(x);
                    } else if (x.k == K_BOOL) {
                        mem(o, "ld", "t0", so, "s0");
                        mem(o, "ld", "t1", to, "s0");
                        if (op == "and") L(o, "and t2, t0, t1");
                        else if (op == "or") L(o, "or t2, t0, t1");
                        else if (op == "eq") { L(o, "xor t2, t0, t1"); L(o, "seqz t2, t2"); }
                        else if (op == "ne") { L(o, "xor t2, t0, t1"); L(o, "snez t2, t2"); }
                        else if (op == "lt") L(o, "slt t2, t0, t1");
                        else if (op == "gt") L(o, "slt t2, t1, t0");
                        else if (op == "le") { L(o, "slt t2, t1, t0"); L(o, "xori t2, t2, 1"); }
                        else if (op == "ge") { L(o, "slt t2, t0, t1"); L(o, "xori t2, t2, 1"); }
                        else L(o, "and t2, t0, t1");
                        mem(o, "sd", "t2", so, "s0");
                        pushT(scalarT(K_BOOL));
                    } else if (x.k == K_FLOAT) {
                        mem(o, "flw", "fa0", so, "s0");
                        mem(o, "flw", "fa1", to, "s0");
                        if (op == "add") L(o, "fadd.s fa0, fa0, fa1");
                        else if (op == "sub") L(o, "fsub.s fa0, fa0, fa1");
                        else if (op == "mul") L(o, "fmul.s fa0, fa0, fa1");
                        else if (op == "div") L(o, "fdiv.s fa0, fa0, fa1");
                        else if (op == "eq") L(o, "feq.s t2, fa0, fa1");
                        else if (op == "ne") { L(o, "feq.s t2, fa0, fa1"); L(o, "xori t2, t2, 1"); }
                        else if (op == "lt") L(o, "flt.s t2, fa0, fa1");
                        else if (op == "gt") L(o, "flt.s t2, fa1, fa0");
                        else if (op == "le") L(o, "fle.s t2, fa0, fa1");
                        else if (op == "ge") L(o, "fle.s t2, fa1, fa0");
                        else L(o, "fadd.s fa0, fa0, fa1");
                        if (op == "eq" || op == "ne" || op == "lt" || op == "gt" || op == "le" || op == "ge") {
                            mem(o, "sd", "t2", so, "s0");
                            pushT(scalarT(K_BOOL));
                        } else {
                            mem(o, "fsw", "fa0", so, "s0");
                            pushT(scalarT(K_FLOAT));
                        }
                    } else if (x.k == K_DOUBLE) {
                        mem(o, "fld", "fa0", so, "s0");
                        mem(o, "fld", "fa1", to, "s0");
                        if (op == "add") L(o, "fadd.d fa0, fa0, fa1");
                        else if (op == "sub") L(o, "fsub.d fa0, fa0, fa1");
                        else if (op == "mul") L(o, "fmul.d fa0, fa0, fa1");
                        else if (op == "div") L(o, "fdiv.d fa0, fa0, fa1");
                        else if (op == "eq") L(o, "feq.d t2, fa0, fa1");
                        else if (op == "ne") { L(o, "feq.d t2, fa0, fa1"); L(o, "xori t2, t2, 1"); }
                        else if (op == "lt") L(o, "flt.d t2, fa0, fa1");
                        else if (op == "gt") L(o, "flt.d t2, fa1, fa0");
                        else if (op == "le") L(o, "fle.d t2, fa0, fa1");
                        else if (op == "ge") L(o, "fle.d t2, fa1, fa0");
                        else L(o, "fadd.d fa0, fa0, fa1");
                        if (op == "eq" || op == "ne" || op == "lt" || op == "gt" || op == "le" || op == "ge") {
                            mem(o, "sd", "t2", so, "s0");
                            pushT(scalarT(K_BOOL));
                        } else {
                            mem(o, "fsd", "fa0", so, "s0");
                            pushT(scalarT(K_DOUBLE));
                        }
                    } else {
                        pushT(scalarT(K_INT));
                    }
                }
            } else if (in.op == "JZ") {
                popT();
                int idx = (int)st.size();
                mem(o, "ld", "t0", slotOff(idx), "s0");
                L(o, "beqz t0, .L_" + fn + "_" + sanitize(in.args[0]));
            } else if (in.op == "JMP") {
                L(o, "j .L_" + fn + "_" + sanitize(in.args[0]));
            } else if (in.op == "CALL") {
                int argc = atoi(in.args[1].c_str());
                int base = (int)st.size() - argc;
                string callee = in.args[0];
                int ir = 0, fr = 0;
                vector<pair<int, Type>> stackArgs;
                for (int k = 0; k < argc; ++k) {
                    Type t = st[base + k];
                    int off = slotOff(base + k);
                    if (t.k == K_FLOAT) {
                        if (fr < 8) {
                            mem(o, "flw", "fa" + to_string(fr), off, "s0");
                            fr++;
                        } else stackArgs.push_back({off, t});
                    } else if (t.k == K_DOUBLE) {
                        if (fr < 8) {
                            mem(o, "fld", "fa" + to_string(fr), off, "s0");
                            fr++;
                        } else stackArgs.push_back({off, t});
                    } else {
                        if (ir < 8) {
                            mem(o, "ld", "a" + to_string(ir), off, "s0");
                            ir++;
                        } else stackArgs.push_back({off, t});
                    }
                }
                int nstack = (int)stackArgs.size();
                int adj = 0;
                if (nstack > 0) {
                    adj = alignUp(8 * nstack, 16);
                    spAdd(o, -adj);
                    for (int j = 0; j < nstack; ++j) {
                        Type t = stackArgs[j].second;
                        int off = stackArgs[j].first;
                        if (t.k == K_FLOAT) {
                            mem(o, "flw", "ft0", off, "s0");
                            mem(o, "fsw", "ft0", 8 * j, "sp");
                        } else if (t.k == K_DOUBLE) {
                            mem(o, "fld", "ft0", off, "s0");
                            mem(o, "fsd", "ft0", 8 * j, "sp");
                        } else {
                            mem(o, "ld", "t1", off, "s0");
                            mem(o, "sd", "t1", 8 * j, "sp");
                        }
                    }
                }
                bool isBuiltin = builtinRet(callee) != K_ERR;
                if (isBuiltin) L(o, "call " + callee);
                else L(o, "call cact_f_" + callee);
                if (nstack > 0) spAdd(o, adj);
                Kind rt = retKind(callee);
                for (int k = 0; k < argc; ++k) popT();
                if (rt != K_VOID) {
                    int off = slotOff(base);
                    if (rt == K_FLOAT) mem(o, "fsw", "fa0", off, "s0");
                    else if (rt == K_DOUBLE) mem(o, "fsd", "fa0", off, "s0");
                    else mem(o, "sd", "a0", off, "s0");
                    pushT(scalarT(rt));
                }
            } else if (in.op == "RET") {
                if (f.ret != K_VOID) {
                    Type t = popT();
                    int idx = (int)st.size();
                    int off = slotOff(idx);
                    if (t.k == K_FLOAT) mem(o, "flw", "fa0", off, "s0");
                    else if (t.k == K_DOUBLE) mem(o, "fld", "fa0", off, "s0");
                    else mem(o, "ld", "a0", off, "s0");
                }
                L(o, "j .L_" + fn + "_ret");
            }
        }

        o << ".L_" << fn << "_ret:\n";
        mem(o, "ld", "ra", F - 8, "s0");
        mem(o, "ld", "s0", F - 16, "s0");
        spAdd(o, F);
        L(o, "ret");
        o << ".size cact_f_" << f.name << ", .-cact_f_" << f.name << "\n";
    }

    // ---- dataflow-based emission (handles short-circuit joins) ----
    vector<vector<Type>> stateIn;
    vector<char> reach;

    void resolveScope() {
        scopes.clear();
        curLocal = 0;
        resolved.assign(f.code.size(), nullptr);
        scopes.push_back({});
        for (auto& p : f.params) {
            Var* v = makeVar(p.base, p.dims);
            if (!p.dims.empty()) {
                v->isArrayParam = true;
                v->size = 8;
                curLocal = alignUp(curLocal, 8);
                v->offset = curLocal;
                curLocal += 8;
            } else {
                int es = elemSize(p.base);
                curLocal = alignUp(curLocal, min(es, 8));
                v->offset = curLocal;
                v->size = es;
                curLocal += es;
            }
            paramVars.push_back(v);
            scopes.back()[p.name] = v;
        }
        for (size_t i = 0; i < f.code.size(); ++i) {
            const Instr& in = f.code[i];
            if (in.op == "ENTER") {
                scopes.push_back({});
            } else if (in.op == "LEAVE") {
                if (scopes.size() > 1) scopes.pop_back();
            } else if (in.op == "DECL") {
                Kind b = kindOf(in.args[0]);
                string nm;
                vector<int> dims;
                parseNameDims(in.args[1], nm, dims);
                Var* v = makeVar(b, dims);
                int es = elemSize(b);
                int al = min(es, 8);
                curLocal = alignUp(curLocal, al);
                v->offset = curLocal;
                curLocal += v->size;
                scopes.back()[nm] = v;
                resolved[i] = v;
            } else if (in.op == "ADDR") {
                resolved[i] = lookup(in.args[0]);
            }
        }
    }

    static bool typeVecEq(const vector<Type>& a, const vector<Type>& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i].k != b[i].k || a[i].base != b[i].base || a[i].dims != b[i].dims) return false;
        }
        return true;
    }

    vector<Type> applyInstr(const Instr& in, size_t i, const vector<Type>& st) {
        vector<Type> s = st;
        if (in.op == "PUSH") {
            s.push_back(scalarT(kindOf(in.args[0])));
        } else if (in.op == "ADDR") {
            Var* v = resolved[i];
            Type t;
            t.k = K_ADDR;
            if (v) { t.base = v->base; t.dims = v->dims; }
            s.push_back(t);
        } else if (in.op == "INDEX") {
            if (s.size() >= 2) {
                s.pop_back();
                Type a = s.back();
                s.pop_back();
                if (!a.dims.empty()) a.dims.erase(a.dims.begin());
                a.k = K_ADDR;
                s.push_back(a);
            }
        } else if (in.op == "LOAD") {
            if (!s.empty()) {
                Type a = s.back();
                s.pop_back();
                s.push_back(scalarT(a.base));
            }
        } else if (in.op == "STORE") {
            if (s.size() >= 2) { s.pop_back(); s.pop_back(); }
        } else if (in.op == "OP") {
            const string& op = in.args[0];
            if (op == "pos" || op == "neg") {
                if (!s.empty()) {
                    Type a = s.back();
                    s.pop_back();
                    s.push_back(a);
                }
            } else if (op == "not") {
                if (!s.empty()) {
                    s.pop_back();
                    s.push_back(scalarT(K_BOOL));
                }
            } else if (s.size() >= 2) {
                s.pop_back();
                Type a = s.back();
                s.pop_back();
                if (op == "eq" || op == "ne" || op == "lt" || op == "gt" || op == "le" || op == "ge" || op == "and" || op == "or")
                    s.push_back(scalarT(K_BOOL));
                else
                    s.push_back(a);
            }
        } else if (in.op == "JZ") {
            if (!s.empty()) s.pop_back();
        } else if (in.op == "CALL") {
            int argc = atoi(in.args[1].c_str());
            for (int k = 0; k < argc && !s.empty(); ++k) s.pop_back();
            Kind r = retKind(in.args[0]);
            if (r != K_VOID) s.push_back(scalarT(r));
        } else if (in.op == "RET") {
            if (f.ret != K_VOID && !s.empty()) s.pop_back();
        }
        return s;
    }

    void computeDataflow() {
        size_t N = f.code.size();
        stateIn.assign(N, {});
        reach.assign(N, 0);
        map<string, int> lbl;
        for (size_t i = 0; i < N; ++i)
            if (f.code[i].op == "LABEL" && !f.code[i].args.empty()) lbl[f.code[i].args[0]] = (int)i;
        deque<int> wq;
        if (N > 0) { reach[0] = 1; stateIn[0] = {}; wq.push_back(0); }
        maxDepth = 0;
        bool conflict = false;
        int guard = 0;
        while (!wq.empty() && guard < 2000000) {
            int i = wq.front();
            wq.pop_front();
            guard++;
            vector<Type> out = applyInstr(f.code[i], (size_t)i, stateIn[i]);
            maxDepth = max(maxDepth, (int)stateIn[i].size());
            maxDepth = max(maxDepth, (int)out.size());
            auto pushSucc = [&](int s) {
                if (s < 0 || s >= (int)N) return;
                if (!reach[s]) {
                    reach[s] = 1;
                    stateIn[s] = out;
                    wq.push_back(s);
                } else if (!typeVecEq(stateIn[s], out)) {
                    conflict = true;
                }
            };
            if (f.code[i].op == "JMP") {
                auto it = lbl.find(f.code[i].args[0]);
                if (it != lbl.end()) pushSucc(it->second);
            } else if (f.code[i].op == "JZ") {
                pushSucc(i + 1);
                auto it = lbl.find(f.code[i].args[0]);
                if (it != lbl.end()) pushSucc(it->second);
            } else if (f.code[i].op == "RET") {
            } else {
                pushSucc(i + 1);
            }
        }
        if (conflict) std::cerr << "warning: stack state conflict in " << f.name << "\n";
        vstackBase = alignUp(curLocal, 8);
        F = alignUp(16 + vstackBase + 8 * maxDepth, 16);
    }

    void emit2(ostringstream& o) {
        resolveScope();
        computeDataflow();

        o << "\n.text\n.align 1\n";
        o << ".globl cact_f_" << f.name << "\n";
        o << ".type cact_f_" << f.name << ", @function\n";
        o << "cact_f_" << f.name << ":\n";
        spAdd(o, -F);
        mem(o, "sd", "ra", F - 8, "sp");
        mem(o, "sd", "s0", F - 16, "sp");
        L(o, "mv s0, sp");

        {
            int ir = 0, fr = 0, stk = 0;
            for (size_t k = 0; k < f.params.size(); ++k) {
                Var* v = paramVars[k];
                Kind b = f.params[k].base;
                int off = v->offset;
                if (v->isArrayParam) {
                    if (ir < 8) {
                        mem(o, "sd", "a" + to_string(ir), off, "s0");
                        ir++;
                    } else {
                        int soff = F + 8 * stk++;
                        mem(o, "ld", "t1", soff, "s0");
                        mem(o, "sd", "t1", off, "s0");
                    }
                } else if (b == K_FLOAT) {
                    if (fr < 8) {
                        mem(o, "fsw", "fa" + to_string(fr), off, "s0");
                        fr++;
                    } else {
                        int soff = F + 8 * stk++;
                        mem(o, "flw", "ft0", soff, "s0");
                        mem(o, "fsw", "ft0", off, "s0");
                    }
                } else if (b == K_DOUBLE) {
                    if (fr < 8) {
                        mem(o, "fsd", "fa" + to_string(fr), off, "s0");
                        fr++;
                    } else {
                        int soff = F + 8 * stk++;
                        mem(o, "fld", "ft0", soff, "s0");
                        mem(o, "fsd", "ft0", off, "s0");
                    }
                } else {
                    string reg = "a" + to_string(ir);
                    if (ir < 8) {
                        ir++;
                    } else {
                        int soff = F + 8 * stk++;
                        mem(o, "ld", "t1", soff, "s0");
                        reg = "t1";
                    }
                    if (b == K_CHAR || b == K_BOOL) mem(o, "sb", reg, off, "s0");
                    else mem(o, "sw", reg, off, "s0");
                }
            }
        }

        for (size_t i = 0; i < f.code.size(); ++i) {
            if (!reach[i]) continue;
            const Instr& in = f.code[i];
            const vector<Type>& stt = stateIn[i];
            int n = (int)stt.size();
            if (in.op == "ENTER" || in.op == "LEAVE") {
                continue;
            } else if (in.op == "LABEL") {
                o << ".L_" << fn << "_" << sanitize(in.args[0]) << ":\n";
            } else if (in.op == "DECL") {
                Var* v = resolved[i];
                if (v) emitZero(o, v->offset, v->size);
            } else if (in.op == "PUSH") {
                Lit lit;
                parsePush(in, lit);
                int off = slotOff(n);
                if (lit.k == K_INT || lit.k == K_CHAR || lit.k == K_BOOL) {
                    L(o, "li t0, " + to_string(lit.i));
                    mem(o, "sd", "t0", off, "s0");
                } else if (lit.k == K_FLOAT) {
                    float fv = (float)lit.f;
                    uint32_t bits;
                    memcpy(&bits, &fv, 4);
                    L(o, "li t0, " + to_string((unsigned long long)bits));
                    mem(o, "sw", "t0", off, "s0");
                } else if (lit.k == K_DOUBLE) {
                    uint64_t bits;
                    memcpy(&bits, &lit.f, 8);
                    L(o, "li t0, " + hex64(bits));
                    mem(o, "sd", "t0", off, "s0");
                }
            } else if (in.op == "ADDR") {
                Var* v = resolved[i];
                if (v) {
                    if (v->isGlobal) L(o, "la t0, cact_g_" + v->label);
                    else if (v->isArrayParam) mem(o, "ld", "t0", v->offset, "s0");
                    else laS0(o, "t0", v->offset);
                }
                mem(o, "sd", "t0", slotOff(n), "s0");
            } else if (in.op == "INDEX") {
                Type a = (n >= 2) ? stt[n - 2] : scalarT(K_ERR);
                int idx = n - 2;
                vector<int> rest;
                if (!a.dims.empty()) rest.assign(a.dims.begin() + 1, a.dims.end());
                long long stride = elemSize(a.base);
                for (int d : rest) stride *= (d > 0 ? d : 1);
                mem(o, "ld", "t0", slotOff(idx), "s0");
                mem(o, "ld", "t1", slotOff(idx + 1), "s0");
                L(o, "li t2, " + to_string(stride));
                L(o, "mul t1, t1, t2");
                L(o, "add t0, t0, t1");
                mem(o, "sd", "t0", slotOff(idx), "s0");
            } else if (in.op == "LOAD") {
                Type a = stt[n - 1];
                int idx = n - 1;
                mem(o, "ld", "t0", slotOff(idx), "s0");
                if (a.base == K_INT) {
                    mem(o, "lw", "t1", 0, "t0");
                    mem(o, "sd", "t1", slotOff(idx), "s0");
                } else if (a.base == K_CHAR || a.base == K_BOOL) {
                    mem(o, "lbu", "t1", 0, "t0");
                    mem(o, "sd", "t1", slotOff(idx), "s0");
                } else if (a.base == K_FLOAT) {
                    mem(o, "flw", "ft0", 0, "t0");
                    mem(o, "fsw", "ft0", slotOff(idx), "s0");
                } else if (a.base == K_DOUBLE) {
                    mem(o, "fld", "ft0", 0, "t0");
                    mem(o, "fsd", "ft0", slotOff(idx), "s0");
                }
            } else if (in.op == "STORE") {
                Type v = stt[n - 1];
                int idx = n - 2;
                mem(o, "ld", "t0", slotOff(idx), "s0");
                if (v.k == K_INT) {
                    mem(o, "ld", "t1", slotOff(idx + 1), "s0");
                    mem(o, "sw", "t1", 0, "t0");
                } else if (v.k == K_CHAR || v.k == K_BOOL) {
                    mem(o, "ld", "t1", slotOff(idx + 1), "s0");
                    mem(o, "sb", "t1", 0, "t0");
                } else if (v.k == K_FLOAT) {
                    mem(o, "flw", "ft0", slotOff(idx + 1), "s0");
                    mem(o, "fsw", "ft0", 0, "t0");
                } else if (v.k == K_DOUBLE) {
                    mem(o, "fld", "ft0", slotOff(idx + 1), "s0");
                    mem(o, "fsd", "ft0", 0, "t0");
                }
            } else if (in.op == "OP") {
                const string& op = in.args[0];
                if (op == "pos") {
                } else if (op == "neg") {
                    Type t = stt[n - 1];
                    int idx = n - 1;
                    if (t.k == K_INT) {
                        mem(o, "ld", "t1", slotOff(idx), "s0");
                        L(o, "negw t1, t1");
                        mem(o, "sd", "t1", slotOff(idx), "s0");
                    } else if (t.k == K_FLOAT) {
                        mem(o, "flw", "ft0", slotOff(idx), "s0");
                        L(o, "fneg.s ft0, ft0");
                        mem(o, "fsw", "ft0", slotOff(idx), "s0");
                    } else if (t.k == K_DOUBLE) {
                        mem(o, "fld", "ft0", slotOff(idx), "s0");
                        L(o, "fneg.d ft0, ft0");
                        mem(o, "fsd", "ft0", slotOff(idx), "s0");
                    }
                } else if (op == "not") {
                    int idx = n - 1;
                    mem(o, "ld", "t1", slotOff(idx), "s0");
                    L(o, "seqz t1, t1");
                    mem(o, "sd", "t1", slotOff(idx), "s0");
                } else {
                    Type x = stt[n - 2];
                    int idx = n - 2;
                    int so = slotOff(idx), to = slotOff(idx + 1);
                    if (x.k == K_INT || x.k == K_CHAR) {
                        mem(o, "ld", "t0", so, "s0");
                        mem(o, "ld", "t1", to, "s0");
                        if (op == "add") L(o, "addw t2, t0, t1");
                        else if (op == "sub") L(o, "subw t2, t0, t1");
                        else if (op == "mul") L(o, "mulw t2, t0, t1");
                        else if (op == "div") L(o, "divw t2, t0, t1");
                        else if (op == "mod") L(o, "remw t2, t0, t1");
                        else if (op == "lt") L(o, "slt t2, t0, t1");
                        else if (op == "gt") L(o, "slt t2, t1, t0");
                        else if (op == "le") { L(o, "slt t2, t1, t0"); L(o, "xori t2, t2, 1"); }
                        else if (op == "ge") { L(o, "slt t2, t0, t1"); L(o, "xori t2, t2, 1"); }
                        else if (op == "eq") { L(o, "xor t2, t0, t1"); L(o, "seqz t2, t2"); }
                        else if (op == "ne") { L(o, "xor t2, t0, t1"); L(o, "snez t2, t2"); }
                        else { L(o, "addw t2, t0, t1"); }
                        mem(o, "sd", "t2", so, "s0");
                    } else if (x.k == K_BOOL) {
                        mem(o, "ld", "t0", so, "s0");
                        mem(o, "ld", "t1", to, "s0");
                        if (op == "and") L(o, "and t2, t0, t1");
                        else if (op == "or") L(o, "or t2, t0, t1");
                        else if (op == "eq") { L(o, "xor t2, t0, t1"); L(o, "seqz t2, t2"); }
                        else if (op == "ne") { L(o, "xor t2, t0, t1"); L(o, "snez t2, t2"); }
                        else if (op == "lt") L(o, "slt t2, t0, t1");
                        else if (op == "gt") L(o, "slt t2, t1, t0");
                        else if (op == "le") { L(o, "slt t2, t1, t0"); L(o, "xori t2, t2, 1"); }
                        else if (op == "ge") { L(o, "slt t2, t0, t1"); L(o, "xori t2, t2, 1"); }
                        else L(o, "and t2, t0, t1");
                        mem(o, "sd", "t2", so, "s0");
                    } else if (x.k == K_FLOAT) {
                        mem(o, "flw", "fa0", so, "s0");
                        mem(o, "flw", "fa1", to, "s0");
                        if (op == "add") L(o, "fadd.s fa0, fa0, fa1");
                        else if (op == "sub") L(o, "fsub.s fa0, fa0, fa1");
                        else if (op == "mul") L(o, "fmul.s fa0, fa0, fa1");
                        else if (op == "div") L(o, "fdiv.s fa0, fa0, fa1");
                        else if (op == "eq") L(o, "feq.s t2, fa0, fa1");
                        else if (op == "ne") { L(o, "feq.s t2, fa0, fa1"); L(o, "xori t2, t2, 1"); }
                        else if (op == "lt") L(o, "flt.s t2, fa0, fa1");
                        else if (op == "gt") L(o, "flt.s t2, fa1, fa0");
                        else if (op == "le") L(o, "fle.s t2, fa0, fa1");
                        else if (op == "ge") L(o, "fle.s t2, fa1, fa0");
                        else L(o, "fadd.s fa0, fa0, fa1");
                        if (op == "eq" || op == "ne" || op == "lt" || op == "gt" || op == "le" || op == "ge") {
                            mem(o, "sd", "t2", so, "s0");
                        } else {
                            mem(o, "fsw", "fa0", so, "s0");
                        }
                    } else if (x.k == K_DOUBLE) {
                        mem(o, "fld", "fa0", so, "s0");
                        mem(o, "fld", "fa1", to, "s0");
                        if (op == "add") L(o, "fadd.d fa0, fa0, fa1");
                        else if (op == "sub") L(o, "fsub.d fa0, fa0, fa1");
                        else if (op == "mul") L(o, "fmul.d fa0, fa0, fa1");
                        else if (op == "div") L(o, "fdiv.d fa0, fa0, fa1");
                        else if (op == "eq") L(o, "feq.d t2, fa0, fa1");
                        else if (op == "ne") { L(o, "feq.d t2, fa0, fa1"); L(o, "xori t2, t2, 1"); }
                        else if (op == "lt") L(o, "flt.d t2, fa0, fa1");
                        else if (op == "gt") L(o, "flt.d t2, fa1, fa0");
                        else if (op == "le") L(o, "fle.d t2, fa0, fa1");
                        else if (op == "ge") L(o, "fle.d t2, fa1, fa0");
                        else L(o, "fadd.d fa0, fa0, fa1");
                        if (op == "eq" || op == "ne" || op == "lt" || op == "gt" || op == "le" || op == "ge") {
                            mem(o, "sd", "t2", so, "s0");
                        } else {
                            mem(o, "fsd", "fa0", so, "s0");
                        }
                    }
                }
            } else if (in.op == "JZ") {
                int idx = n - 1;
                mem(o, "ld", "t0", slotOff(idx), "s0");
                L(o, "beqz t0, .L_" + fn + "_" + sanitize(in.args[0]));
            } else if (in.op == "JMP") {
                L(o, "j .L_" + fn + "_" + sanitize(in.args[0]));
            } else if (in.op == "CALL") {
                int argc = atoi(in.args[1].c_str());
                int base = n - argc;
                string callee = in.args[0];
                int ir = 0, fr = 0;
                vector<pair<int, Type>> stackArgs;
                for (int k = 0; k < argc; ++k) {
                    Type t = stt[base + k];
                    int off = slotOff(base + k);
                    if (t.k == K_FLOAT) {
                        if (fr < 8) {
                            mem(o, "flw", "fa" + to_string(fr), off, "s0");
                            fr++;
                        } else stackArgs.push_back({off, t});
                    } else if (t.k == K_DOUBLE) {
                        if (fr < 8) {
                            mem(o, "fld", "fa" + to_string(fr), off, "s0");
                            fr++;
                        } else stackArgs.push_back({off, t});
                    } else {
                        if (ir < 8) {
                            mem(o, "ld", "a" + to_string(ir), off, "s0");
                            ir++;
                        } else stackArgs.push_back({off, t});
                    }
                }
                int nstack = (int)stackArgs.size();
                int adj = 0;
                if (nstack > 0) {
                    adj = alignUp(8 * nstack, 16);
                    spAdd(o, -adj);
                    for (int j = 0; j < nstack; ++j) {
                        Type t = stackArgs[j].second;
                        int off = stackArgs[j].first;
                        if (t.k == K_FLOAT) {
                            mem(o, "flw", "ft0", off, "s0");
                            mem(o, "fsw", "ft0", 8 * j, "sp");
                        } else if (t.k == K_DOUBLE) {
                            mem(o, "fld", "ft0", off, "s0");
                            mem(o, "fsd", "ft0", 8 * j, "sp");
                        } else {
                            mem(o, "ld", "t1", off, "s0");
                            mem(o, "sd", "t1", 8 * j, "sp");
                        }
                    }
                }
                bool isBuiltin = builtinRet(callee) != K_ERR;
                if (isBuiltin) L(o, "call " + callee);
                else L(o, "call cact_f_" + callee);
                if (nstack > 0) spAdd(o, adj);
                Kind rt = retKind(callee);
                if (rt != K_VOID) {
                    int off = slotOff(base);
                    if (rt == K_FLOAT) mem(o, "fsw", "fa0", off, "s0");
                    else if (rt == K_DOUBLE) mem(o, "fsd", "fa0", off, "s0");
                    else mem(o, "sd", "a0", off, "s0");
                }
            } else if (in.op == "RET") {
                if (f.ret != K_VOID) {
                    Type t = stt[n - 1];
                    int off = slotOff(n - 1);
                    if (t.k == K_FLOAT) mem(o, "flw", "fa0", off, "s0");
                    else if (t.k == K_DOUBLE) mem(o, "fld", "fa0", off, "s0");
                    else mem(o, "ld", "a0", off, "s0");
                }
                L(o, "j .L_" + fn + "_ret");
            }
        }

        o << ".L_" << fn << "_ret:\n";
        mem(o, "ld", "ra", F - 8, "s0");
        mem(o, "ld", "s0", F - 16, "s0");
        spAdd(o, F);
        L(o, "ret");
        o << ".size cact_f_" << f.name << ", .-cact_f_" << f.name << "\n";
    }
};

}  // namespace

std::string optimizeIR(const std::string& ir, int optLevel) {
    if (optLevel <= 0) return ir;
    Prog p = parseIR(ir);
    for (auto& f : p.funcs) {
        for (int iter = 0; iter < 200; ++iter) {
            bool ch = false;
            ch = foldPass(f.code) || ch;
            ch = algebraicPass(f.code) || ch;
            ch = controlFlowPass(f.code) || ch;
            if (!ch) break;
        }
    }
    return serializeIR(p);
}

std::string generateRV64(const std::string& ir) {
    Prog prog = parseIR(ir);
    deque<unique_ptr<Var>> gpool;
    map<string, Var*> gmap;
    for (auto& g : prog.globals) {
        auto v = make_unique<Var>();
        v->base = g.base;
        v->dims = g.dims;
        v->isGlobal = true;
        v->label = g.name;
        gmap[g.name] = v.get();
        gpool.push_back(move(v));
    }
    map<string, Kind> fret;
    for (auto& f : prog.funcs) fret[f.name] = f.ret;

    ostringstream out;
    out << ".option nopic\n";
    out << ".attribute unaligned_access, 0\n";
    out << ".attribute stack_align, 16\n\n";

    out << ".bss\n";
    for (auto& g : prog.globals) {
        int es = elemSize(g.base);
        long long cnt = 1;
        for (int d : g.dims) cnt *= (d > 0 ? d : 1);
        long long size = cnt * es;
        int al = 0;
        while ((1 << al) < es) al++;
        out << ".align " << al << "\n";
        out << ".globl cact_g_" << g.name << "\n";
        out << ".type cact_g_" << g.name << ", @object\n";
        out << ".size cact_g_" << g.name << ", " << size << "\n";
        out << "cact_g_" << g.name << ":\n";
        out << "  .zero " << size << "\n";
    }

    for (auto& f : prog.funcs) {
        FuncGen fg(f, gmap, fret);
        fg.emit2(out);
    }

    out << "\n.text\n.align 1\n";
    out << ".globl main\n";
    out << ".type main, @function\n";
    out << "main:\n";
    out << "  addi sp, sp, -16\n";
    out << "  sd ra, 8(sp)\n";
    out << "  call cact_f___global_init\n";
    out << "  call cact_f_main\n";
    out << "  ld ra, 8(sp)\n";
    out << "  addi sp, sp, 16\n";
    out << "  ret\n";
    out << ".size main, .-main\n";

    return out.str();
}
