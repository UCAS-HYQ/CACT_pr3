#include <iostream>
#include <fstream>
#include <string>
#include <exception>

#include "antlr4-runtime.h"
#include "CACTLexer.h"
#include "CACTParser.h"
#include "semantic.h"
#include "codegen.h"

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

int main(int argc, const char *argv[]) {
    std::string inputFile;
    bool emitIR = false;
    std::string irOut;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "-emit-IR") emitIR = true;
        else if (a == "-o") {
            if (i + 1 < argc) irOut = argv[++i];
        } else if (a.size() > 1 && a[0] == '-') {
            // ignore unknown option
        } else {
            inputFile = a;
        }
    }
    if (inputFile.empty()) {
        std::cerr << "usage: " << argv[0] << " <source.cact> [-emit-IR] [-o out.ll]" << std::endl;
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
        if (irOut.empty()) {
            std::cout << ir;
        } else {
            std::ofstream ofs(irOut);
            if (!ofs.is_open()) {
                std::cerr << "can not write: " << irOut << std::endl;
                return 2;
            }
            ofs << ir;
        }
    }
    return 0;
}
