#ifndef VSS_PARSER_H
#define VSS_PARSER_H

#include "lexer.h"
#include "ast.h"

typedef struct {
    VSS_Lexer *lexer;
    const VSS_Token *tokens;
    size_t token_count;
    size_t token_pos;
    VSS_Token current;
    VSS_Token previous;
    bool had_error;
    bool panic_mode;
    VSS_DiagList *diag_list;
} VSS_Parser;

void vss_parser_init(VSS_Parser *parser, VSS_Lexer *lexer);
void vss_parser_init_tokens(VSS_Parser *parser, const VSS_Token *tokens, size_t token_count);
void vss_parser_set_diagnostics(VSS_Parser *parser, VSS_DiagList *diags);
VSS_Block vss_parse_program(VSS_Parser *parser);

#endif
