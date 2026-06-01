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
    if(argc<=1) return 1;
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
            const char* outputFilename = "output.ir";
            if (argc >= 3) {
                outputFilename = argv[2];
            }
            translateProgram(ast_root, outputFilename);

            // Generate MIPS assembly from the IR
            const char* mipsFilename = "output.s";
            if (argc >= 4) {
                mipsFilename = argv[3];
            }
            generateMIPS(outputFilename, mipsFilename);
        }

        // Clean up
        freeTree(ast_root);
        cleanupSemantics();
    }

    return 0;
}
