#include <iostream>
#include <fstream>
#include <string>
#include <exception>

#include "antlr4-runtime.h"
#include "CACTLexer.h"
#include "CACTParser.h"
#include "semantic.h"
#include "codegen.h"
#include "rvgen.h"

using namespace antlr4;

class CountingErrorListener : public BaseErrorListener {
public:
    int errors = 0;

    void syntaxError(Recognizer *, Token *, size_t line, size_t charPositionInLine,
                     const std::string &msg, std::exception_ptr) override {
        ++errors;
        std::cerr << "line " << line << ":" << charPositionInLine << " " << msg << std::endl;
    }
};

static std::string replaceExt(const std::string& path) {
    std::string name = path;
    size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name = name.substr(slash + 1);
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos) name = name.substr(0, dot);
    return name + ".s";
}

int main(int argc, const char *argv[]) {
    std::string inputFile;
    bool emitIR = false;
    int optLevel = 0;
    std::string outPath;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "-emit-IR") emitIR = true;
        else if (a == "-S") { /* assembly is the default output */ }
        else if (a == "-O0") { optLevel = 0; }
        else if (a == "-O1") { optLevel = 1; }
        else if (a == "-O2") { optLevel = 1; }
        else if (a == "-o") {
            if (i + 1 < argc) outPath = argv[++i];
        } else if (a.size() > 1 && a[0] == '-') {
            // ignore unknown option
        } else {
            inputFile = a;
        }
    }
    if (inputFile.empty()) {
        std::cerr << "usage: " << argv[0] << " <source.cact> [-emit-IR] [-S] [-O0|-O1|-O2] [-o out]" << std::endl;
        return 2;
    }

    std::ifstream stream(inputFile);
    if (!stream.is_open()) {
        std::cerr << "Failed to open file: " << inputFile << std::endl;
        return 2;
    }

    ANTLRInputStream input(stream);
    CACTLexer lexer(&input);
    CommonTokenStream tokens(&lexer);
    CACTParser parser(&tokens);

    lexer.removeErrorListeners();
    parser.removeErrorListeners();

    CountingErrorListener listener;
    lexer.addErrorListener(&listener);
    parser.addErrorListener(&listener);

    auto *tree = parser.compUnit();
    if (listener.errors != 0) return 1;

    Semantic sem;
    sem.analyze(tree);
    if (sem.errors != 0) return 1;

    if (emitIR) {
        Codegen cg(sem);
        std::string ir = cg.generate(tree);
        if (optLevel > 0) ir = optimizeIR(ir, optLevel);
        if (outPath.empty()) {
            std::cout << ir;
        } else {
            std::ofstream ofs(outPath);
            if (!ofs.is_open()) {
                std::cerr << "can not write: " << outPath << std::endl;
                return 2;
            }
            ofs << ir;
        }
    } else {
        Codegen cg(sem);
        std::string ir = cg.generate(tree);
        if (optLevel > 0) ir = optimizeIR(ir, optLevel);
        std::string asmText = generateRV64(ir);
        std::string target = outPath.empty() ? replaceExt(inputFile) : outPath;
        std::ofstream ofs(target);
        if (!ofs.is_open()) {
            std::cerr << "can not write: " << target << std::endl;
            return 2;
        }
        ofs << asmText;
    }
    return 0;
}
