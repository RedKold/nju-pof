#include <stdio.h>
#include "tree/tree.h"
#include "syntax.tab.h"
#include "semantics.h"
#include "translate.h"
#include "codegen.h"

// Declare the AST root from syntax.y
extern TreeNode* ast_root;
extern int has_error;

int main(int argc, char**argv)
{
    if(argc<=1) {
        fprintf(stderr,
            "Usage: %s <input.cmm> [output.s] [output.ir]\n"
            "\n"
            "  input.cmm   C-- source file (required)\n"
            "  output.s    MIPS assembly   (default: output.s)\n"
            "  output.ir   IR output file  (default: output.ir)\n"
            "\n"
            "Examples:\n"
            "  %s test.cmm\n"
            "  %s test.cmm test.s\n"
            "  %s test.cmm test.s test.ir\n",
            argv[0], argv[0], argv[0], argv[0]);
        return 1;
    }
    FILE*f = fopen(argv[1], "r");
    if(!f){
        perror(argv[1]);
        return 1;
    }

    yyrestart(f);
    yyparse();

    // If no syntax errors, perform semantic analysis
    if (!has_error && ast_root) {
        analyzeSemantics(ast_root);

        // If no semantic errors, generate intermediate code
        if (getSemanticErrorCount() == 0) {
            const char* mipsFilename = "output.s";
            const char* irFilename = "output.ir";
            if (argc >= 3) {
                mipsFilename = argv[2];
            }
            if (argc >= 4) {
                irFilename = argv[3];
            }
            translateProgram(ast_root, irFilename);

            // Generate MIPS assembly from the IR
            generateMIPS(irFilename, mipsFilename);
        }

        // Clean up
        freeTree(ast_root);
        cleanupSemantics();
    }

    return 0;
}
