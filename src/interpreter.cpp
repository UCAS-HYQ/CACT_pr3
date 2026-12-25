#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <deque>
#include <algorithm>

using namespace std;

enum class Kind { INT, FLOAT, DOUBLE, BOOL, CHAR, ADDR, VOID };

struct Var;

struct Value {
    Kind kind = Kind::VOID;
    long long i = 0;
    double d = 0;
    Var* var = nullptr;
    size_t off = 0;
    int dimsLeft = 0;
};

struct Var {
    Kind kind = Kind::INT;
    vector<int> dims;
    vector<Value> data;
    Var* aliasTarget = nullptr;
    size_t aliasOffset = 0;
    int aliasDimsLeft = 0;
};

struct Instr {
    string op;
    vector<string> args;
};

struct Func {
    string name;
    string ret;
    vector<string> paramTypes;
    vector<string> paramNames;
    vector<vector<int>> paramDims;
    vector<Instr> code;
    bool builtin = false;
};

static Kind kindOf(const string& s) {
    if (s == "int") return Kind::INT;
    if (s == "float") return Kind::FLOAT;
    if (s == "double") return Kind::DOUBLE;
    if (s == "bool") return Kind::BOOL;
    if (s == "char") return Kind::CHAR;
    return Kind::VOID;
}

static Value zeroValue(Kind k) {
    Value v;
    v.kind = k;
    return v;
}

static void parseNameDims(const string& s, string& name, vector<int>& dims) {
    size_t b = s.find('[');
    if (b == string::npos) {
        name = s;
        return;
    }
    name = s.substr(0, b);
    size_t p = b;
    while (p < s.size() && s[p] == '[') {
        size_t e = s.find(']', p);
        if (e == string::npos) break;
        dims.push_back(stoi(s.substr(p + 1, e - p - 1)));
        p = e + 1;
    }
}

static void parseTyped(const string& tok, string& type, string& name, vector<int>& dims) {
    size_t c = tok.find(':');
    type = tok.substr(0, c);
    string rest = tok.substr(c + 1);
    parseNameDims(rest, name, dims);
}

class Interp {
public:
    vector<Func> funcs;
    unordered_map<string, Func*> fmap;
    map<string, Var*> globalVars;
    deque<Var> globalStore;

    struct Frame {
        vector<unordered_map<string, Var*>> scopes;
        deque<Var> vars;
    };
    deque<Frame> frames;
    vector<Value> stk;

    Value pop() {
        Value v = stk.back();
        stk.pop_back();
        return v;
    }
    void push(const Value& v) { stk.push_back(v); }
    void runtimeError(const string& msg) {
        cerr << "runtime error: " << msg << endl;
        exit(1);
    }

    Var* lookupVar(const string& name, int fi) {
        Frame& fr = frames[fi];
        for (int i = (int)fr.scopes.size() - 1; i >= 0; --i) {
            auto it = fr.scopes[i].find(name);
            if (it != fr.scopes[i].end()) return it->second;
        }
        auto it = globalVars.find(name);
        if (it != globalVars.end()) return it->second;
        return nullptr;
    }

    Value makeAddr(Var* v) {
        Value a;
        a.kind = Kind::ADDR;
        size_t off = 0;
        if (v->aliasTarget) {
            off = v->aliasOffset;
            a.dimsLeft = v->aliasDimsLeft;
            v = v->aliasTarget;
        } else {
            a.dimsLeft = (int)v->dims.size();
        }
        a.var = v;
        a.off = off;
        return a;
    }

    void execFunc(Func* f, const vector<Value>& args, Value& out) {
        frames.push_back(Frame{});
        int fi = (int)frames.size() - 1;
        frames[fi].scopes.push_back({});
        for (size_t i = 0; i < f->paramNames.size(); ++i) {
            Var nv;
            if (f->paramDims[i].empty()) {
                nv.kind = kindOf(f->paramTypes[i]);
                nv.data.push_back(args[i]);
            } else {
                if (args[i].kind != Kind::ADDR) runtimeError("array parameter expects array");
                nv.kind = args[i].var->kind;
                nv.dims = args[i].var->dims;
                nv.aliasTarget = args[i].var;
                nv.aliasOffset = args[i].off;
                nv.aliasDimsLeft = args[i].dimsLeft;
            }
            frames[fi].vars.push_back(nv);
            frames[fi].scopes[0][f->paramNames[i]] = &frames[fi].vars.back();
        }

        unordered_map<string, size_t> labels;
        for (size_t i = 0; i < f->code.size(); ++i) {
            if (f->code[i].op == "LABEL" && !f->code[i].args.empty()) labels[f->code[i].args[0]] = i;
        }

        size_t pc = 0;
        const vector<Instr>& code = f->code;
        out = Value{};
        out.kind = Kind::VOID;
        while (pc < code.size()) {
            const Instr& in = code[pc];
            const string& op = in.op;
            if (op == "ENTER") {
                frames[fi].scopes.push_back({});
            } else if (op == "LEAVE") {
                frames[fi].scopes.pop_back();
            } else if (op == "DECL") {
                string type = in.args[0];
                string name;
                vector<int> dims;
                parseNameDims(in.args[1], name, dims);
                Var nv;
                nv.kind = kindOf(type);
                nv.dims = dims;
                size_t n = 1;
                for (int d : dims) n *= (size_t)(d > 0 ? d : 1);
                nv.data.assign(dims.empty() ? 1 : n, zeroValue(nv.kind));
                frames[fi].vars.push_back(nv);
                frames[fi].scopes.back()[name] = &frames[fi].vars.back();
            } else if (op == "PUSH") {
                string type = in.args[0];
                string lit = in.args[1];
                Value v;
                Kind k = kindOf(type);
                v.kind = k;
                if (k == Kind::INT || k == Kind::CHAR) {
                    v.i = stoll(lit, nullptr, 0);
                } else if (k == Kind::FLOAT || k == Kind::DOUBLE) {
                    v.d = stod(lit);
                } else if (k == Kind::BOOL) {
                    v.i = (lit == "true") ? 1 : 0;
                }
                push(v);
            } else if (op == "ADDR") {
                Var* v = lookupVar(in.args[0], fi);
                if (!v) runtimeError("unknown variable " + in.args[0]);
                push(makeAddr(v));
            } else if (op == "INDEX") {
                Value idx = pop();
                Value a = pop();
                if (a.kind != Kind::ADDR) runtimeError("INDEX on non-address");
                Var* r = a.var;
                int cur = (int)r->dims.size() - a.dimsLeft;
                if (cur < 0 || cur >= (int)r->dims.size()) runtimeError("too many indices");
                size_t stride = 1;
                for (int j = cur + 1; j < (int)r->dims.size(); ++j) stride *= (size_t)(r->dims[j] > 0 ? r->dims[j] : 1);
                long long ix = idx.i;
                if (ix < 0) runtimeError("negative array index");
                a.off += (size_t)ix * stride;
                a.dimsLeft--;
                if (a.off >= r->data.size()) runtimeError("array index out of bounds");
                push(a);
            } else if (op == "LOAD") {
                Value a = pop();
                if (a.kind != Kind::ADDR) runtimeError("LOAD on non-address");
                push(a.var->data[a.off]);
            } else if (op == "STORE") {
                Value v = pop();
                Value a = pop();
                if (a.kind != Kind::ADDR) runtimeError("STORE on non-address");
                a.var->data[a.off] = v;
            } else if (op == "OP") {
                doOp(in.args[0]);
            } else if (op == "LABEL") {
                // no-op
            } else if (op == "JMP") {
                auto it = labels.find(in.args[0]);
                if (it == labels.end()) runtimeError("unknown label " + in.args[0]);
                pc = it->second;
                continue;
            } else if (op == "JZ") {
                Value c = pop();
                bool b = (c.i != 0);
                if (!b) {
                    auto it = labels.find(in.args[0]);
                    if (it == labels.end()) runtimeError("unknown label " + in.args[0]);
                    pc = it->second;
                    continue;
                }
            } else if (op == "CALL") {
                string name = in.args[0];
                int argc = stoi(in.args[1]);
                vector<Value> a(argc);
                for (int i = argc - 1; i >= 0; --i) a[i] = pop();
                Value rv;
                callFunc(name, a, rv);
                if (rv.kind != Kind::VOID) push(rv);
            } else if (op == "RET") {
                if (f->ret != "void") {
                    out = pop();
                } else {
                    out = Value{};
                    out.kind = Kind::VOID;
                }
                frames.pop_back();
                return;
            }
            pc++;
        }
        frames.pop_back();
    }

    void doOp(const string& op) {
        if (op == "not") {
            Value a = pop();
            a.i = (a.i == 0) ? 1 : 0;
            a.kind = Kind::BOOL;
            push(a);
            return;
        }
        if (op == "neg" || op == "pos") {
            Value a = pop();
            if (a.kind == Kind::INT) {
                if (op == "neg") a.i = -a.i;
            } else if (a.kind == Kind::FLOAT) {
                if (op == "neg") a.d = -(double)(float)a.d;
            } else if (a.kind == Kind::DOUBLE) {
                if (op == "neg") a.d = -a.d;
            }
            push(a);
            return;
        }
        Value b = pop();
        Value a = pop();
        if (op == "add" || op == "sub" || op == "mul" || op == "div" || op == "mod") {
            Value r;
            r.kind = a.kind;
            if (a.kind == Kind::INT) {
                long long x = a.i, y = b.i;
                if (op == "add") r.i = x + y;
                else if (op == "sub") r.i = x - y;
                else if (op == "mul") r.i = x * y;
                else if (op == "div") { if (y == 0) runtimeError("integer division by zero"); r.i = x / y; }
                else { if (y == 0) runtimeError("integer modulo by zero"); r.i = x % y; }
            } else if (a.kind == Kind::FLOAT) {
                float x = (float)a.d, y = (float)b.d;
                float z = 0;
                if (op == "add") z = x + y;
                else if (op == "sub") z = x - y;
                else if (op == "mul") z = x * y;
                else if (op == "div") z = x / y;
                else { r.kind = Kind::INT; r.i = (long long)((long long)x % (long long)y); push(r); return; }
                r.d = (double)z;
            } else if (a.kind == Kind::DOUBLE) {
                double x = a.d, y = b.d;
                double z = 0;
                if (op == "add") z = x + y;
                else if (op == "sub") z = x - y;
                else if (op == "mul") z = x * y;
                else if (op == "div") z = x / y;
                else { r.kind = Kind::INT; r.i = (long long)((long long)x % (long long)y); push(r); return; }
                r.d = z;
            }
            push(r);
            return;
        }
        if (op == "lt" || op == "gt" || op == "le" || op == "ge") {
            bool res = false;
            if (a.kind == Kind::INT) {
                if (op == "lt") res = a.i < b.i;
                else if (op == "gt") res = a.i > b.i;
                else if (op == "le") res = a.i <= b.i;
                else res = a.i >= b.i;
            } else if (a.kind == Kind::FLOAT) {
                float x = (float)a.d, y = (float)b.d;
                if (op == "lt") res = x < y;
                else if (op == "gt") res = x > y;
                else if (op == "le") res = x <= y;
                else res = x >= y;
            } else if (a.kind == Kind::DOUBLE) {
                double x = a.d, y = b.d;
                if (op == "lt") res = x < y;
                else if (op == "gt") res = x > y;
                else if (op == "le") res = x <= y;
                else res = x >= y;
            }
            Value r; r.kind = Kind::BOOL; r.i = res ? 1 : 0; push(r); return;
        }
        if (op == "eq" || op == "ne") {
            bool eq = false;
            if (a.kind == Kind::FLOAT || a.kind == Kind::DOUBLE) eq = (a.d == b.d);
            else eq = (a.i == b.i);
            Value r; r.kind = Kind::BOOL; r.i = (op == "eq") ? (eq ? 1 : 0) : (eq ? 0 : 1); push(r); return;
        }
        if (op == "and" || op == "or") {
            bool res = (op == "and") ? (a.i != 0 && b.i != 0) : (a.i != 0 || b.i != 0);
            Value r; r.kind = Kind::BOOL; r.i = res ? 1 : 0; push(r); return;
        }
        runtimeError("unknown op " + op);
    }

    void callFunc(const string& name, vector<Value>& args, Value& out) {
        if (name == "print_int") {
            printf("%d\n", (int)args[0].i);
            out = Value{}; out.kind = Kind::VOID; return;
        }
        if (name == "print_float") {
            printf("%g\n", (double)(float)args[0].d);
            out = Value{}; out.kind = Kind::VOID; return;
        }
        if (name == "print_double") {
            printf("%g\n", args[0].d);
            out = Value{}; out.kind = Kind::VOID; return;
        }
        if (name == "print_bool") {
            puts(args[0].i ? "true" : "false");
            out = Value{}; out.kind = Kind::VOID; return;
        }
        if (name == "print_char") {
            putchar((int)args[0].i);
            out = Value{}; out.kind = Kind::VOID; return;
        }
        if (name == "get_int") {
            int x = 0;
            if (scanf("%d", &x) != 1) x = 0;
            out = Value{}; out.kind = Kind::INT; out.i = x; return;
        }
        if (name == "get_float") {
            float x = 0;
            if (scanf("%f", &x) != 1) x = 0;
            out = Value{}; out.kind = Kind::FLOAT; out.d = (double)x; return;
        }
        if (name == "get_double") {
            double x = 0;
            if (scanf("%lf", &x) != 1) x = 0;
            out = Value{}; out.kind = Kind::DOUBLE; out.d = x; return;
        }
        if (name == "get_char") {
            char c = 0;
            if (scanf(" %c", &c) != 1) c = 0;
            out = Value{}; out.kind = Kind::CHAR; out.i = (unsigned char)c; return;
        }
        auto it = fmap.find(name);
        if (it == fmap.end()) runtimeError("unknown function " + name);
        execFunc(it->second, args, out);
    }

    bool load(const string& path) {
        ifstream in(path);
        if (!in.is_open()) {
            cerr << "cannot open " << path << endl;
            return false;
        }
        string line;
        Func* cur = nullptr;
        bool inFunc = false;
        while (getline(in, line)) {
            // trim
            size_t b = line.find_first_not_of(" \t\r\n");
            if (b == string::npos) continue;
            size_t e = line.find_last_not_of(" \t\r\n");
            string s = line.substr(b, e - b + 1);
            if (s.empty() || s[0] == ';' || s[0] == '#') continue;
            if (s.rfind(".global", 0) == 0) {
                istringstream iss(s);
                string kw, tok;
                iss >> kw >> tok;
                string st; string name; vector<int> dims;
                parseTyped(tok, st, name, dims);
                Var v;
                v.kind = kindOf(st);
                v.dims = dims;
                size_t n = 1;
                for (int d : dims) n *= (size_t)(d > 0 ? d : 1);
                v.data.assign(dims.empty() ? 1 : n, zeroValue(v.kind));
                globalStore.push_back(v);
                globalVars[name] = &globalStore.back();
                continue;
            }
            if (s.rfind(".func", 0) == 0) {
                istringstream iss(s);
                vector<string> toks;
                string t;
                while (iss >> t) toks.push_back(t);
                Func f;
                f.name = toks.size() > 1 ? toks[1] : "";
                f.ret = toks.size() > 2 ? toks[2] : "void";
                int np = toks.size() > 3 ? stoi(toks[3]) : 0;
                for (int i = 0; i < np; ++i) {
                    string st, name; vector<int> dims;
                    parseTyped(toks[4 + i], st, name, dims);
                    f.paramTypes.push_back(st);
                    f.paramNames.push_back(name);
                    f.paramDims.push_back(dims);
                }
                funcs.push_back(f);
                cur = &funcs.back();
                inFunc = true;
                continue;
            }
            if (s == ".end") {
                inFunc = false;
                cur = nullptr;
                continue;
            }
            if (!inFunc || !cur) continue;
            istringstream iss(s);
            Instr ins;
            iss >> ins.op;
            string t;
            while (iss >> t) ins.args.push_back(t);
            cur->code.push_back(ins);
        }
        for (auto& f : funcs) fmap[f.name] = &f;
        return true;
    }

    int run() {
        auto it0 = fmap.find("__global_init");
        if (it0 != fmap.end()) {
            Value v;
            execFunc(it0->second, {}, v);
        }
        auto itm = fmap.find("main");
        if (itm == fmap.end()) {
            cerr << "no main function in IR" << endl;
            return 1;
        }
        Value r;
        execFunc(itm->second, {}, r);
        return (int)r.i;
    }
};

int main(int argc, char** argv) {
    if (argc < 2) {
        cerr << "usage: interpreter <ir-file>" << endl;
        return 2;
    }
    Interp ip;
    if (!ip.load(argv[1])) return 2;
    return ip.run();
}
