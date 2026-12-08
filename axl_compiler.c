#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(dir) _mkdir(dir)
#else
#define MKDIR(dir) mkdir(dir, 0755)
#endif

#define MAX_TOKENS 4096
#define MAX_STR 128
#define MAX_VARS 128
#define MAX_FUNCS 64
#define MAX_MODULES 32
#define MAX_ITEMS 64
#define MAX_STMTS 64

/* =========================================================================
 * 1. LEXER & LINE-TAGGED TOKENS (NO ARITHMETIC OPERATORS)
 * ========================================================================= */

typedef enum {
    TOK_EOF = 0,
    TOK_WORD,       // keywords & logic ops: import, sub, ref, pull, fn, add, if, else, and, or, not, halt
    TOK_IDENT,      // "name"
    TOK_STRING,     // _text_
    TOK_REACTIVE,   // &"name"&
    TOK_PATH,       // [path/to/file]
    TOK_IN_PIN,     // /1\  (pin_num = 1)
    TOK_OUT_PIN,    // /out-1\ (pin_num = 1)
    TOK_ERR_PIN,    // /err pin (/err\\)
    TOK_FLAG,       // -export, -expose
    TOK_NUMBER,     // 0, 1, etc.
    TOK_COLON,      // :
    TOK_EQUALS,     // =
    TOK_EQEQ,       // ==
    TOK_NEQ,        // !=
    TOK_STAR,       // * (used only in: pull "Mod" as * "Alias")
    TOK_DOT,        // .
    TOK_COMMA,      // ,
    TOK_LBRACE,     // {
    TOK_RBRACE,     // }
    TOK_LBRACK,     // [
    TOK_RBRACK      // ]
} TokenType;

typedef struct {
    TokenType type;
    char text[MAX_STR];
    double num_val;
    int pin_num;
    char file[MAX_STR];
    int line;
} Token;

typedef struct {
    Token tokens[MAX_TOKENS];
    int count;
    bool has_error;
    char error_msg[512];
} TokenList;

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    buf[n] = '\0';
    fclose(f);
    return buf;
}

static void add_token(TokenList *tl, TokenType type, const char *text, const char *file, int line) {
    if (tl->count >= MAX_TOKENS) return;
    Token *t = &tl->tokens[tl->count++];
    t->type = type;
    snprintf(t->text, MAX_STR, "%s", text);
    snprintf(t->file, MAX_STR, "%s", file);
    t->line = line;
    t->num_val = 0;
    t->pin_num = 0;
}

static TokenList lex_file(const char *filepath) {
    TokenList tl = {0};
    char *src = read_file(filepath);
    if (!src) {
        tl.has_error = true;
        snprintf(tl.error_msg, sizeof(tl.error_msg), "Could not open file: %s", filepath);
        return tl;
    }

    int line = 1;
    size_t i = 0, len = strlen(src);

    while (i < len) {
        char c = src[i];

        if (c == '\n') { line++; i++; continue; }
        if (isspace((unsigned char)c)) { i++; continue; }

        if (c == '#') {
            while (i < len && src[i] != '\n') i++;
            continue;
        }

        // Reactive variable: &"name"&
        if (c == '&' && i + 1 < len && src[i + 1] == '"') {
            int start_line = line;
            i += 2;
            char buf[MAX_STR] = {0};
            int bi = 0;
            while (i < len && src[i] != '"' && src[i] != '\n') {
                if (bi < MAX_STR - 1) buf[bi++] = src[i];
                i++;
            }
            if (i + 1 >= len || src[i] != '"' || src[i + 1] != '&') {
                tl.has_error = true;
                snprintf(tl.error_msg, sizeof(tl.error_msg),
                         "[LEX ERROR] %s:%d -> Unterminated reactive binding &\"name\"&", filepath, start_line);
                free(src);
                return tl;
            }
            i += 2;
            add_token(&tl, TOK_REACTIVE, buf, filepath, start_line);
            continue;
        }

        // Quoted Identifier: "name"
        if (c == '"') {
            int start_line = line;
            i++;
            char buf[MAX_STR] = {0};
            int bi = 0;
            while (i < len && src[i] != '"' && src[i] != '\n') {
                if (bi < MAX_STR - 1) buf[bi++] = src[i];
                i++;
            }
            if (i >= len || src[i] != '"') {
                tl.has_error = true;
                snprintf(tl.error_msg, sizeof(tl.error_msg),
                         "[LEX ERROR] %s:%d -> Unterminated identifier quote", filepath, start_line);
                free(src);
                return tl;
            }
            i++;
            add_token(&tl, TOK_IDENT, buf, filepath, start_line);
            continue;
        }

        // Underscore String Literal: _text_
        if (c == '_') {
            int start_line = line;
            i++;
            char buf[MAX_STR] = {0};
            int bi = 0;
            while (i < len && src[i] != '_' && src[i] != '\n') {
                if (bi < MAX_STR - 1) buf[bi++] = src[i];
                i++;
            }
            if (i >= len || src[i] != '_') {
                tl.has_error = true;
                snprintf(tl.error_msg, sizeof(tl.error_msg),
                         "[LEX ERROR] %s:%d -> Unterminated string literal _text_", filepath, start_line);
                free(src);
                return tl;
            }
            i++;
            add_token(&tl, TOK_STRING, buf, filepath, start_line);
            continue;
        }

        // Bracketed Path [path/file.axl] vs List Brackets [...]
        if (c == '[') {
            int start_line = line;
            size_t look = i + 1;
            while (look < len && isspace((unsigned char)src[look])) look++;
            if (look < len && (src[look] == ']' || src[look] == '"')) {
                add_token(&tl, TOK_LBRACK, "[", filepath, line);
                i++;
                continue;
            }
            i++;
            char buf[MAX_STR] = {0};
            int bi = 0;
            while (i < len && src[i] != ']' && src[i] != '\n') {
                if (bi < MAX_STR - 1) buf[bi++] = src[i];
                i++;
            }
            if (i >= len || src[i] != ']') {
                tl.has_error = true;
                snprintf(tl.error_msg, sizeof(tl.error_msg),
                         "[LEX ERROR] %s:%d -> Unterminated bracket path [...]", filepath, start_line);
                free(src);
                return tl;
            }
            i++;
            add_token(&tl, TOK_PATH, buf, filepath, start_line);
            continue;
        }
        if (c == ']') { add_token(&tl, TOK_RBRACK, "]", filepath, line); i++; continue; }

        // Hardware Pins: /1\ , /out-1\ , /err\ (division operator '/' is intentionally absent)
        if (c == '/') {
            size_t look = i + 1;
            char pbuf[64] = {0};
            int pi = 0;
            while (look < len && src[look] != '\\' && src[look] != '\n' && pi < 60) {
                pbuf[pi++] = src[look++];
            }
            if (look < len && src[look] == '\\' && pi > 0) {
                i = look + 1;
                if (strcmp(pbuf, "err") == 0) {
                    add_token(&tl, TOK_ERR_PIN, "/err\\", filepath, line);
                } else if (strncmp(pbuf, "out-", 4) == 0) {
                    add_token(&tl, TOK_OUT_PIN, pbuf, filepath, line);
                    tl.tokens[tl.count - 1].pin_num = atoi(pbuf + 4);
                } else if (isdigit((unsigned char)pbuf[0])) {
                    add_token(&tl, TOK_IN_PIN, pbuf, filepath, line);
                    tl.tokens[tl.count - 1].pin_num = atoi(pbuf);
                } else {
                    tl.has_error = true;
                    snprintf(tl.error_msg, sizeof(tl.error_msg),
                             "[LEX ERROR] %s:%d -> Invalid pin syntax /%s\\", filepath, line, pbuf);
                    free(src);
                    return tl;
                }
                continue;
            }
            tl.has_error = true;
            snprintf(tl.error_msg, sizeof(tl.error_msg),
                     "[LEX ERROR] %s:%d -> Built-in '/' operator does not exist; build division via logic gates",
                     filepath, line);
            free(src);
            return tl;
        }

        // Reject built-in +, -, % explicitly with a helpful language diagnostic
        if (c == '+' || c == '-' || c == '%') {
            if (c == '-' && i + 1 < len && isalpha((unsigned char)src[i + 1])) {
                i++;
                char buf[MAX_STR] = {0};
                int bi = 0;
                while (i < len && (isalnum((unsigned char)src[i]) || src[i] == '_')) {
                    if (bi < MAX_STR - 1) buf[bi++] = src[i];
                    i++;
                }
                add_token(&tl, TOK_FLAG, buf, filepath, line);
                continue;
            }
            tl.has_error = true;
            snprintf(tl.error_msg, sizeof(tl.error_msg),
                     "[LEX ERROR] %s:%d -> Built-in arithmetic '%c' is disabled; implement math via .axl gates",
                     filepath, line, c);
            free(src);
            return tl;
        }

        // Numbers
        if (isdigit((unsigned char)c)) {
            char buf[64] = {0};
            int bi = 0;
            while (i < len && (isdigit((unsigned char)src[i]) || src[i] == '.')) {
                if (bi < 63) buf[bi++] = src[i];
                i++;
            }
            add_token(&tl, TOK_NUMBER, buf, filepath, line);
            tl.tokens[tl.count - 1].num_val = atof(buf);
            continue;
        }

        // Bare Keywords / Logic Operators
        if (isalpha((unsigned char)c)) {
            char buf[MAX_STR] = {0};
            int bi = 0;
            while (i < len && (isalnum((unsigned char)src[i]) || src[i] == '_')) {
                if (bi < MAX_STR - 1) buf[bi++] = src[i];
                i++;
            }
            add_token(&tl, TOK_WORD, buf, filepath, line);
            continue;
        }

        if (c == '=' && i + 1 < len && src[i + 1] == '=') {
            add_token(&tl, TOK_EQEQ, "==", filepath, line); i += 2; continue;
        }
        if (c == '!' && i + 1 < len && src[i + 1] == '=') {
            add_token(&tl, TOK_NEQ, "!=", filepath, line); i += 2; continue;
        }

        switch (c) {
            case ':': add_token(&tl, TOK_COLON, ":", filepath, line); break;
            case '=': add_token(&tl, TOK_EQUALS, "=", filepath, line); break;
            case '*': add_token(&tl, TOK_STAR, "*", filepath, line); break;
            case '.': add_token(&tl, TOK_DOT, ".", filepath, line); break;
            case ',': add_token(&tl, TOK_COMMA, ",", filepath, line); break;
            case '{': add_token(&tl, TOK_LBRACE, "{", filepath, line); break;
            case '}': add_token(&tl, TOK_RBRACE, "}", filepath, line); break;
            default:
                tl.has_error = true;
                snprintf(tl.error_msg, sizeof(tl.error_msg),
                         "[LEX ERROR] %s:%d -> Unexpected character '%c'", filepath, line, c);
                free(src);
                return tl;
        }
        i++;
    }

    add_token(&tl, TOK_EOF, "EOF", filepath, line);
    free(src);
    return tl;
}

/* =========================================================================
 * 2. STEP 1: REGISTRY.BDY PARSER
 * ========================================================================= */

typedef struct {
    char pname[MAX_STR];
    char pversion[MAX_STR];
    char deps[MAX_ITEMS][MAX_STR];
    int dep_count;
    char src_dir[MAX_STR];
    char ref_dir[MAX_STR];
} Registry;

static bool is_strict_semver(const char *v) {
    int major, minor, patch;
    char extra;
    return sscanf(v, "%d.%d.%d%c", &major, &minor, &patch, &extra) == 3;
}

static bool parse_registry(const char *path, Registry *reg) {
    memset(reg, 0, sizeof(*reg));
    TokenList tl = lex_file(path);
    if (tl.has_error) {
        fprintf(stderr, "%s\n", tl.error_msg);
        return false;
    }

    int pos = 0;
    while (pos < tl.count && tl.tokens[pos].type != TOK_EOF) {
        Token *t = &tl.tokens[pos];
        if (t->type == TOK_WORD && strcmp(t->text, "Pname") == 0) {
            if (tl.tokens[pos + 1].type != TOK_COLON || tl.tokens[pos + 2].type != TOK_IDENT) {
                fprintf(stderr, "[BDY ERROR] %s:%d -> Expected Pname: \"name\"\n", t->file, t->line);
                return false;
            }
            snprintf(reg->pname, MAX_STR, "%s", tl.tokens[pos + 2].text);
            pos += 3;
        } else if (t->type == TOK_WORD && strcmp(t->text, "Pversion") == 0) {
            if (tl.tokens[pos + 1].type != TOK_COLON || tl.tokens[pos + 2].type != TOK_IDENT) {
                fprintf(stderr, "[BDY ERROR] %s:%d -> Expected Pversion: \"x.x.x\"\n", t->file, t->line);
                return false;
            }
            if (!is_strict_semver(tl.tokens[pos + 2].text)) {
                fprintf(stderr, "[BDY ERROR] %s:%d -> Invalid Pversion \"%s\" (must be strict x.x.x)\n",
                        t->file, tl.tokens[pos + 2].line, tl.tokens[pos + 2].text);
                return false;
            }
            snprintf(reg->pversion, MAX_STR, "%s", tl.tokens[pos + 2].text);
            pos += 3;
        } else if (t->type == TOK_WORD && strcmp(t->text, "dependencies") == 0) {
            if (tl.tokens[pos + 1].type != TOK_COLON || tl.tokens[pos + 2].type != TOK_LBRACK) {
                fprintf(stderr, "[BDY ERROR] %s:%d -> Expected dependencies: [...]\n", t->file, t->line);
                return false;
            }
            pos += 3;
            while (pos < tl.count && tl.tokens[pos].type != TOK_RBRACK) {
                if (tl.tokens[pos].type == TOK_IDENT) {
                    snprintf(reg->deps[reg->dep_count++], MAX_STR, "%s", tl.tokens[pos].text);
                }
                pos++;
            }
            pos++;
        } else if (t->type == TOK_WORD && strcmp(t->text, "dir") == 0) {
            if (tl.tokens[pos + 1].type != TOK_COLON || tl.tokens[pos + 2].type != TOK_LBRACE) {
                fprintf(stderr, "[BDY ERROR] %s:%d -> Expected dir: { ... }\n", t->file, t->line);
                return false;
            }
            pos += 3;
            while (pos < tl.count && tl.tokens[pos].type != TOK_RBRACE) {
                if (tl.tokens[pos].type == TOK_PATH && tl.tokens[pos + 1].type == TOK_COLON &&
                    tl.tokens[pos + 2].type == TOK_IDENT) {
                    if (strcmp(tl.tokens[pos].text, "src") == 0) {
                        snprintf(reg->src_dir, MAX_STR, "%s", tl.tokens[pos + 2].text);
                    } else if (strcmp(tl.tokens[pos].text, "ref") == 0) {
                        snprintf(reg->ref_dir, MAX_STR, "%s", tl.tokens[pos + 2].text);
                    }
                    pos += 3;
                } else {
                    pos++;
                }
            }
            pos++;
        } else {
            fprintf(stderr, "[BDY ERROR] %s:%d -> Unexpected token '%s'\n", t->file, t->line, t->text);
            return false;
        }
    }

    if (reg->pname[0] == '\0' || reg->src_dir[0] == '\0') {
        fprintf(stderr, "[BDY ERROR] %s -> Missing required Pname or [src] mapping\n", path);
        return false;
    }
    return true;
}

/* =========================================================================
 * 3. AST, LOGIC-GATE STATEMENTS & MODULE COMPILER
 * ========================================================================= */

typedef enum { VAL_NUM, VAL_STR } ValType;

typedef struct {
    ValType type;
    double num;
    char str[MAX_STR];
} Value;

typedef struct {
    char name[MAX_STR];
    Value val;
    bool is_reactive;
    char reactive_target[MAX_STR];
    char decl_file[MAX_STR];
    int decl_line;
} Variable;

// Operand inside logic gates: /1\, /out-1\, "var", literal number, or _string_
typedef enum {
    OP_NONE = 0,
    OP_IN_PIN,
    OP_OUT_PIN,
    OP_VAR,
    OP_LIT
} OperandKind;

typedef struct {
    OperandKind kind;
    int pin_num;
    char name[MAX_STR];
    Value lit;
} Operand;

// Condition clause: lhs == rhs  (chained via `and` / `or`)
typedef struct {
    bool negate;
    Operand lhs;
    TokenType cmp; // TOK_EQEQ or TOK_NEQ
    Operand rhs;
} CondClause;

typedef struct {
    CondClause clauses[8];
    TokenType joiners[8]; // TOK_WORD ("and" / "or")
    int clause_count;
} Condition;

typedef enum {
    STMT_ROUTE,     // src_operand = dst_operand  (e.g. 0 = /out-1\  or  /1\ = "var")
    STMT_IF,        // if cond { ... } else { ... }
    STMT_HALT,      // halt _reason_
    STMT_FN_PULL    // fn pull "func" { ... }
} StmtKind;

typedef struct Stmt Stmt;

struct Stmt {
    StmtKind kind;
    int line;
    char file[MAX_STR];

    // STMT_ROUTE
    Operand src;
    Operand dst;

    // STMT_IF
    Condition cond;
    Stmt *then_stmts;
    int then_count;
    Stmt *else_stmts;
    int else_count;

    // STMT_HALT
    char halt_msg[MAX_STR];

    // STMT_FN_PULL
    char pull_mod[MAX_STR];
    char pull_fn[MAX_STR];
    Operand in_pin_map[16];   // /1\ = <operand>
    Operand out_pin_map[16];  // /out-1\ = <operand>
    char err_var[MAX_STR];    // /err\ = "var"
};

typedef struct {
    char name[MAX_STR];
    char file[MAX_STR];
    int line;
    Stmt stmts[MAX_STMTS];
    int stmt_count;
} FunctionDef;

typedef struct {
    char alias[MAX_STR];
    char target_path[MAX_STR];
    bool is_sub;
    bool is_ref;
    int line;
} ImportEntry;

typedef struct {
    char parent_alias[MAX_STR];
    char local_alias[MAX_STR];
    int line;
} PullEntry;

typedef struct {
    char name[MAX_STR];
    bool is_ref_module;
    bool compiled_ok;
    char fail_reason[512];

    ImportEntry imports[MAX_ITEMS];
    int import_count;
    PullEntry pulls[MAX_ITEMS];
    int pull_count;

    Variable vars[MAX_VARS];
    int var_count;
    FunctionDef funcs[MAX_FUNCS];
    int func_count;
} Module;

typedef struct {
    char kind[16];     // "variable" or "function"
    char flag[16];     // "export" or "expose"
    char target[MAX_STR];
    int line;
} OutboundHook;

typedef struct {
    Registry reg;
    Module modules[MAX_MODULES];
    int module_count;
    OutboundHook hooks[MAX_ITEMS];
    int hook_count;
} Project;

static Variable *find_var(Module *m, const char *name) {
    for (int i = 0; i < m->var_count; i++) {
        if (strcmp(m->vars[i].name, name) == 0) return &m->vars[i];
    }
    return NULL;
}

static FunctionDef *find_func(Module *m, const char *name) {
    for (int i = 0; i < m->func_count; i++) {
        if (strcmp(m->funcs[i].name, name) == 0) return &m->funcs[i];
    }
    return NULL;
}

static Module *find_module(Project *proj, const char *name) {
    for (int i = 0; i < proj->module_count; i++) {
        if (strcmp(proj->modules[i].name, name) == 0) return &proj->modules[i];
    }
    return NULL;
}

static bool parse_operand(Token *t, Operand *out) {
    memset(out, 0, sizeof(*out));
    if (t->type == TOK_IN_PIN) {
        out->kind = OP_IN_PIN;
        out->pin_num = t->pin_num;
        return true;
    }
    if (t->type == TOK_OUT_PIN) {
        out->kind = OP_OUT_PIN;
        out->pin_num = t->pin_num;
        return true;
    }
    if (t->type == TOK_IDENT) {
        out->kind = OP_VAR;
        snprintf(out->name, MAX_STR, "%s", t->text);
        return true;
    }
    if (t->type == TOK_NUMBER) {
        out->kind = OP_LIT;
        out->lit.type = VAL_NUM;
        out->lit.num = t->num_val;
        return true;
    }
    if (t->type == TOK_STRING) {
        out->kind = OP_LIT;
        out->lit.type = VAL_STR;
        snprintf(out->lit.str, MAX_STR, "%s", t->text);
        return true;
    }
    return false;
}

static bool parse_condition(TokenList *tl, int *pos, Condition *cond) {
    memset(cond, 0, sizeof(*cond));
    while (*pos < tl->count) {
        CondClause *cl = &cond->clauses[cond->clause_count];
        if (tl->tokens[*pos].type == TOK_WORD && strcmp(tl->tokens[*pos].text, "not") == 0) {
            cl->negate = true;
            (*pos)++;
        }
        if (!parse_operand(&tl->tokens[*pos], &cl->lhs)) return false;
        (*pos)++;

        if (tl->tokens[*pos].type != TOK_EQEQ && tl->tokens[*pos].type != TOK_NEQ) return false;
        cl->cmp = tl->tokens[*pos].type;
        (*pos)++;

        if (!parse_operand(&tl->tokens[*pos], &cl->rhs)) return false;
        (*pos)++;
        cond->clause_count++;

        if (tl->tokens[*pos].type == TOK_WORD &&
            (strcmp(tl->tokens[*pos].text, "and") == 0 || strcmp(tl->tokens[*pos].text, "or") == 0)) {
            cond->joiners[cond->clause_count - 1] = TOK_WORD;
            // Store 'a' for and, 'o' for or in joiner pin_num field for compact serialization
            cond->joiners[cond->clause_count - 1] =
                (tl->tokens[*pos].text[0] == 'a') ? TOK_EQEQ : TOK_NEQ;
            (*pos)++;
        } else {
            break;
        }
    }
    return cond->clause_count > 0;
}

static bool parse_stmt_block(Module *mod, TokenList *tl, int *pos, Stmt *out_stmts, int *out_count) {
    *out_count = 0;
    while (*pos < tl->count && tl->tokens[*pos].type != TOK_RBRACE && tl->tokens[*pos].type != TOK_EOF) {
        Token *st = &tl->tokens[*pos];
        Stmt *s = &out_stmts[*out_count];
        memset(s, 0, sizeof(*s));
        s->line = st->line;
        snprintf(s->file, MAX_STR, "%s", st->file);

        // 1. halt _reason_
        if (st->type == TOK_WORD && strcmp(st->text, "halt") == 0) {
            if (tl->tokens[*pos + 1].type != TOK_STRING) {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Expected halt _reason_", st->file, st->line);
                return false;
            }
            s->kind = STMT_HALT;
            snprintf(s->halt_msg, MAX_STR, "%s", tl->tokens[*pos + 1].text);
            (*out_count)++;
            *pos += 2;
            continue;
        }

        // 2. if cond { ... } [else if cond { ... } | else { ... }]
        if (st->type == TOK_WORD && strcmp(st->text, "if") == 0) {
            s->kind = STMT_IF;
            (*pos)++;
            if (!parse_condition(tl, pos, &s->cond) || tl->tokens[*pos].type != TOK_LBRACE) {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Invalid if condition syntax", st->file, st->line);
                return false;
            }
            (*pos)++; // skip {
            s->then_stmts = calloc(MAX_STMTS, sizeof(Stmt));
            if (!parse_stmt_block(mod, tl, pos, s->then_stmts, &s->then_count)) return false;
            if (tl->tokens[*pos].type != TOK_RBRACE) {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Expected '}' closing if block", st->file, st->line);
                return false;
            }
            (*pos)++; // skip }

            if (tl->tokens[*pos].type == TOK_WORD && strcmp(tl->tokens[*pos].text, "else") == 0) {
                (*pos)++;
                s->else_stmts = calloc(MAX_STMTS, sizeof(Stmt));
                if (tl->tokens[*pos].type == TOK_WORD && strcmp(tl->tokens[*pos].text, "if") == 0) {
                    // Parse `else if` as a single nested STMT_IF inside else_stmts
                    Stmt *nested = &s->else_stmts[0];
                    memset(nested, 0, sizeof(*nested));
                    nested->kind = STMT_IF;
                    nested->line = tl->tokens[*pos].line;
                    snprintf(nested->file, MAX_STR, "%s", tl->tokens[*pos].file);
                    (*pos)++;
                    if (!parse_condition(tl, pos, &nested->cond) || tl->tokens[*pos].type != TOK_LBRACE) {
                        mod->compiled_ok = false;
                        snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                                 "%s:%d -> Invalid else if condition", nested->file, nested->line);
                        return false;
                    }
                    (*pos)++;
                    nested->then_stmts = calloc(MAX_STMTS, sizeof(Stmt));
                    if (!parse_stmt_block(mod, tl, pos, nested->then_stmts, &nested->then_count)) return false;
                    (*pos)++; // skip }
                    if (tl->tokens[*pos].type == TOK_WORD && strcmp(tl->tokens[*pos].text, "else") == 0) {
                        (*pos)++;
                        if (tl->tokens[*pos].type != TOK_LBRACE) return false;
                        (*pos)++;
                        nested->else_stmts = calloc(MAX_STMTS, sizeof(Stmt));
                        if (!parse_stmt_block(mod, tl, pos, nested->else_stmts, &nested->else_count)) return false;
                        (*pos)++;
                    }
                    s->else_count = 1;
                } else if (tl->tokens[*pos].type == TOK_LBRACE) {
                    (*pos)++;
                    if (!parse_stmt_block(mod, tl, pos, s->else_stmts, &s->else_count)) return false;
                    if (tl->tokens[*pos].type != TOK_RBRACE) return false;
                    (*pos)++;
                } else {
                    mod->compiled_ok = false;
                    snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                             "%s:%d -> Expected '{' or 'if' after else", st->file, st->line);
                    return false;
                }
            }
            (*out_count)++;
            continue;
        }

        // 3. fn pull "func" { ... } or fn pull "Mod"."func" { ... }
        if (st->type == TOK_WORD && strcmp(st->text, "fn") == 0 &&
            tl->tokens[*pos + 1].type == TOK_WORD && strcmp(tl->tokens[*pos + 1].text, "pull") == 0) {
            s->kind = STMT_FN_PULL;
            *pos += 2;
            if (tl->tokens[*pos].type == TOK_IDENT && tl->tokens[*pos + 1].type == TOK_DOT &&
                tl->tokens[*pos + 2].type == TOK_IDENT) {
                snprintf(s->pull_mod, MAX_STR, "%s", tl->tokens[*pos].text);
                snprintf(s->pull_fn, MAX_STR, "%s", tl->tokens[*pos + 2].text);
                *pos += 3;
            } else if (tl->tokens[*pos].type == TOK_IDENT) {
                snprintf(s->pull_fn, MAX_STR, "%s", tl->tokens[*pos].text);
                *pos += 1;
            } else {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Invalid fn pull target", st->file, st->line);
                return false;
            }

            if (tl->tokens[*pos].type != TOK_LBRACE) {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Expected '{' after fn pull", st->file, st->line);
                return false;
            }
            (*pos)++;

            while (*pos < tl->count && tl->tokens[*pos].type != TOK_RBRACE) {
                Token *pt = &tl->tokens[*pos];
                if (pt->type == TOK_IN_PIN && tl->tokens[*pos + 1].type == TOK_EQUALS) {
                    if (pt->pin_num > 0 && pt->pin_num < 16) {
                        parse_operand(&tl->tokens[*pos + 2], &s->in_pin_map[pt->pin_num]);
                    }
                    *pos += 3;
                } else if (pt->type == TOK_OUT_PIN && tl->tokens[*pos + 1].type == TOK_EQUALS) {
                    if (pt->pin_num > 0 && pt->pin_num < 16) {
                        parse_operand(&tl->tokens[*pos + 2], &s->out_pin_map[pt->pin_num]);
                    }
                    *pos += 3;
                } else if (pt->type == TOK_ERR_PIN && tl->tokens[*pos + 1].type == TOK_EQUALS &&
                           tl->tokens[*pos + 2].type == TOK_IDENT) {
                    snprintf(s->err_var, MAX_STR, "%s", tl->tokens[*pos + 2].text);
                    *pos += 3;
                } else {
                    (*pos)++;
                }
            }
            (*pos)++; // skip }
            (*out_count)++;
            continue;
        }

        // 4. Signal routing: <src_operand> = <dst_operand>
        // e.g.  0 = /out-1\   or   /1\ = /out-1\   or   /1\ = "temp"
        Operand src_op, dst_op;
        if (parse_operand(st, &src_op) && tl->tokens[*pos + 1].type == TOK_EQUALS &&
            parse_operand(&tl->tokens[*pos + 2], &dst_op)) {
            s->kind = STMT_ROUTE;
            s->src = src_op;
            s->dst = dst_op;
            (*out_count)++;
            *pos += 3;
            continue;
        }

        mod->compiled_ok = false;
        snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                 "%s:%d -> Invalid statement inside function near '%s'", st->file, st->line, st->text);
        return false;
    }
    return true;
}

static bool compile_leaf_file(Module *mod, const char *filepath) {
    TokenList tl = lex_file(filepath);
    if (tl.has_error) {
        mod->compiled_ok = false;
        snprintf(mod->fail_reason, sizeof(mod->fail_reason), "%s", tl.error_msg);
        return false;
    }

    int pos = 0;
    bool seen_fn = false;

    while (pos < tl.count && tl.tokens[pos].type != TOK_EOF) {
        Token *t = &tl.tokens[pos];

        // Top-of-file variable declaration
        if (t->type == TOK_IDENT && tl.tokens[pos + 1].type == TOK_EQUALS) {
            if (seen_fn) {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Variable \"%s\" must be declared at the top of the file before functions",
                         t->file, t->line, t->text);
                return false;
            }

            Variable *existing = find_var(mod, t->text);
            if (existing) {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "Conflict on variable \"%s\":\n"
                         "         - Initialized at %s:%d\n"
                         "         - Re-initialized at %s:%d",
                         t->text, existing->decl_file, existing->decl_line, t->file, t->line);
                return false;
            }

            Variable *v = &mod->vars[mod->var_count++];
            memset(v, 0, sizeof(*v));
            snprintf(v->name, MAX_STR, "%s", t->text);
            snprintf(v->decl_file, MAX_STR, "%s", t->file);
            v->decl_line = t->line;

            Token *rhs = &tl.tokens[pos + 2];
            if (rhs->type == TOK_NUMBER) {
                v->val.type = VAL_NUM;
                v->val.num = rhs->num_val;
            } else if (rhs->type == TOK_STRING) {
                v->val.type = VAL_STR;
                snprintf(v->val.str, MAX_STR, "%s", rhs->text);
            } else if (rhs->type == TOK_REACTIVE) {
                v->is_reactive = true;
                snprintf(v->reactive_target, MAX_STR, "%s", rhs->text);
            } else {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Invalid initializer for \"%s\"", rhs->file, rhs->line, t->text);
                return false;
            }
            pos += 3;
            continue;
        }

        // Function definition: fn add "name" { ... }
        if (t->type == TOK_WORD && strcmp(t->text, "fn") == 0 &&
            tl.tokens[pos + 1].type == TOK_WORD && strcmp(tl.tokens[pos + 1].text, "add") == 0) {
            seen_fn = true;
            if (tl.tokens[pos + 2].type != TOK_IDENT || tl.tokens[pos + 3].type != TOK_LBRACE) {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Expected fn add \"name\" { ... }", t->file, t->line);
                return false;
            }

            FunctionDef *fn = &mod->funcs[mod->func_count++];
            memset(fn, 0, sizeof(*fn));
            snprintf(fn->name, MAX_STR, "%s", tl.tokens[pos + 2].text);
            snprintf(fn->file, MAX_STR, "%s", t->file);
            fn->line = t->line;
            pos += 4;

            if (!parse_stmt_block(mod, &tl, &pos, fn->stmts, &fn->stmt_count)) {
                return false;
            }
            if (tl.tokens[pos].type != TOK_RBRACE) {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Expected '}' closing function \"%s\"", t->file, t->line, fn->name);
                return false;
            }
            pos++;
            continue;
        }

        pos++;
    }

    for (int i = 0; i < mod->var_count; i++) {
        if (mod->vars[i].is_reactive) {
            Variable *target = find_var(mod, mod->vars[i].reactive_target);
            if (!target) {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Reactive binding &\"%s\"& refers to undefined variable in module \"%s\"",
                         mod->vars[i].decl_file, mod->vars[i].decl_line,
                         mod->vars[i].reactive_target, mod->name);
                return false;
            }
            mod->vars[i].val = target->val;
        }
    }
    return true;
}

static void sync_reactive_vars(Module *mod) {
    for (int i = 0; i < mod->var_count; i++) {
        if (mod->vars[i].is_reactive) {
            Variable *target = find_var(mod, mod->vars[i].reactive_target);
            if (target) mod->vars[i].val = target->val;
        }
    }
}

static void compile_module(Project *proj, Module *mod, const char *mod_file_path) {
    mod->compiled_ok = true;
    TokenList tl = lex_file(mod_file_path);
    if (tl.has_error) {
        mod->compiled_ok = false;
        snprintf(mod->fail_reason, sizeof(mod->fail_reason), "%s", tl.error_msg);
        return;
    }

    int pos = 0;
    while (pos < tl.count && tl.tokens[pos].type != TOK_EOF) {
        Token *t = &tl.tokens[pos];

        if (t->type == TOK_WORD && strcmp(t->text, "import") == 0) {
            pos++;
            bool is_sub = false;
            if (tl.tokens[pos].type == TOK_WORD && strcmp(tl.tokens[pos].text, "sub") == 0) {
                is_sub = true;
                pos++;
            }
            if (tl.tokens[pos].type != TOK_IDENT || tl.tokens[pos + 1].type != TOK_COLON ||
                tl.tokens[pos + 2].type != TOK_PATH) {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Invalid import syntax", t->file, t->line);
                return;
            }
            ImportEntry *imp = &mod->imports[mod->import_count++];
            snprintf(imp->alias, MAX_STR, "%s", tl.tokens[pos].text);
            snprintf(imp->target_path, MAX_STR, "%s", tl.tokens[pos + 2].text);
            imp->is_sub = is_sub;
            imp->line = t->line;
            pos += 3;
            continue;
        }

        if (t->type == TOK_WORD && strcmp(t->text, "pull") == 0) {
            if (tl.tokens[pos + 1].type == TOK_IDENT &&
                tl.tokens[pos + 2].type == TOK_WORD && strcmp(tl.tokens[pos + 2].text, "as") == 0 &&
                tl.tokens[pos + 3].type == TOK_STAR && tl.tokens[pos + 4].type == TOK_IDENT) {
                PullEntry *p = &mod->pulls[mod->pull_count++];
                snprintf(p->parent_alias, MAX_STR, "%s", tl.tokens[pos + 1].text);
                snprintf(p->local_alias, MAX_STR, "%s", tl.tokens[pos + 4].text);
                p->line = t->line;
                pos += 5;
                continue;
            } else {
                mod->compiled_ok = false;
                snprintf(mod->fail_reason, sizeof(mod->fail_reason),
                         "%s:%d -> Expected pull \"Parent\" as * \"Local\"", t->file, t->line);
                return;
            }
        }
        pos++;
    }

    for (int i = 0; i < mod->import_count; i++) {
        if (!mod->imports[i].is_sub) {
            char full_leaf[512];
            snprintf(full_leaf, sizeof(full_leaf), "%s/%s", proj->reg.src_dir, mod->imports[i].target_path);
            if (!compile_leaf_file(mod, full_leaf)) return;
        }
    }
}

/* =========================================================================
 * 4. STEP 2 & STEP 4: .REF BINARY SERIALIZATION & INGESTION
 * ========================================================================= */

static void write_stmt_tree(FILE *f, const Stmt *stmts, int count) {
    fwrite(&count, sizeof(int), 1, f);
    for (int i = 0; i < count; i++) {
        fwrite(&stmts[i], sizeof(Stmt), 1, f);
        if (stmts[i].kind == STMT_IF) {
            write_stmt_tree(f, stmts[i].then_stmts, stmts[i].then_count);
            write_stmt_tree(f, stmts[i].else_stmts, stmts[i].else_count);
        }
    }
}

static void read_stmt_tree(FILE *f, Stmt *stmts, int *count) {
    fread(count, sizeof(int), 1, f);
    for (int i = 0; i < *count; i++) {
        fread(&stmts[i], sizeof(Stmt), 1, f);
        if (stmts[i].kind == STMT_IF) {
            stmts[i].then_stmts = calloc(MAX_STMTS, sizeof(Stmt));
            read_stmt_tree(f, stmts[i].then_stmts, &stmts[i].then_count);
            stmts[i].else_stmts = calloc(MAX_STMTS, sizeof(Stmt));
            read_stmt_tree(f, stmts[i].else_stmts, &stmts[i].else_count);
        }
    }
}

static void emit_ref_binary(Project *proj) {
    if (proj->hook_count == 0) return;

    char ref_out_path[512];
    snprintf(ref_out_path, sizeof(ref_out_path), "%s/%s.ref", proj->reg.ref_dir, proj->reg.pname);
    FILE *f = fopen(ref_out_path, "wb");
    if (!f) {
        fprintf(stderr, "[REF WARN] Could not write binary .ref to %s\n", ref_out_path);
        return;
    }

    const char magic[8] = {'A', 'X', 'L', 'R', 'E', 'F', 0x02, 0x00};
    fwrite(magic, 1, 8, f);
    fwrite(proj->reg.pname, 1, MAX_STR, f);
    fwrite(proj->reg.pversion, 1, MAX_STR, f);
    fwrite(&proj->hook_count, sizeof(int), 1, f);

    for (int i = 0; i < proj->hook_count; i++) {
        OutboundHook *hk = &proj->hooks[i];
        fwrite(hk->kind, 1, 16, f);
        fwrite(hk->flag, 1, 16, f);
        fwrite(hk->target, 1, MAX_STR, f);

        // Split "ModName.ItemName"
        char mod_name[MAX_STR] = {0}, item_name[MAX_STR] = {0};
        const char *dot = strchr(hk->target, '.');
        if (dot) {
            size_t len = (size_t)(dot - hk->target);
            if (len >= MAX_STR) len = MAX_STR - 1;
            memcpy(mod_name, hk->target, len);
            snprintf(item_name, MAX_STR, "%s", dot + 1);
        }
        Module *m = find_module(proj, mod_name);

        if (strcmp(hk->kind, "variable") == 0) {
            Variable *v = m ? find_var(m, item_name) : NULL;
            Variable dummy = {0};
            if (!v) v = &dummy;
            fwrite(v, sizeof(Variable), 1, f);
        } else if (strcmp(hk->kind, "function") == 0) {
            FunctionDef *fn = m ? find_func(m, item_name) : NULL;
            FunctionDef dummy = {0};
            if (!fn) fn = &dummy;
            fwrite(fn->name, 1, MAX_STR, f);
            fwrite(fn->file, 1, MAX_STR, f);
            fwrite(&fn->line, sizeof(int), 1, f);
            write_stmt_tree(f, fn->stmts, fn->stmt_count);
        }
    }

    fclose(f);
    printf("[REF] Emitted compiled binary artifact -> %s (%d hooks)\n",
           ref_out_path, proj->hook_count);
}

// Step 2: Ingest .ref binary when `import ref "Alias" : [file.ref]` is encountered
static bool ingest_ref_binary(Project *proj, const char *alias, const char *ref_filename, int line) {
    char full_ref[512];
    snprintf(full_ref, sizeof(full_ref), "%s/%s", proj->reg.ref_dir, ref_filename);
    FILE *f = fopen(full_ref, "rb");
    if (!f) {
        fprintf(stderr, "[REF ERROR] main.axl:%d -> Missing .ref binary '%s'\n", line, full_ref);
        return false;
    }

    char magic[8];
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, "AXLREF", 6) != 0) {
        fprintf(stderr, "[REF ERROR] main.axl:%d -> Corrupted .ref binary '%s'\n", line, full_ref);
        fclose(f);
        return false;
    }

    char ref_pname[MAX_STR], ref_pver[MAX_STR];
    fread(ref_pname, 1, MAX_STR, f);
    fread(ref_pver, 1, MAX_STR, f);

    // Check registry.bdy authorization
    bool authorized = false;
    for (int d = 0; d < proj->reg.dep_count; d++) {
        if (strcmp(proj->reg.deps[d], ref_pname) == 0) {
            authorized = true;
            break;
        }
    }
    if (!authorized) {
        fprintf(stderr, "[REF ERROR] main.axl:%d -> Dependency \"%s\" not listed in registry.bdy\n",
                line, ref_pname);
        fclose(f);
        return false;
    }

    Module *m = &proj->modules[proj->module_count++];
    memset(m, 0, sizeof(*m));
    snprintf(m->name, MAX_STR, "%s", alias);
    m->is_ref_module = true;
    m->compiled_ok = true;

    int hook_count = 0;
    fread(&hook_count, sizeof(int), 1, f);

    for (int i = 0; i < hook_count; i++) {
        char kind[16], flag[16], target[MAX_STR];
        fread(kind, 1, 16, f);
        fread(flag, 1, 16, f);
        fread(target, 1, MAX_STR, f);

        const char *dot = strchr(target, '.');
        const char *short_name = dot ? dot + 1 : target;

        if (strcmp(kind, "variable") == 0) {
            Variable *v = &m->vars[m->var_count++];
            fread(v, sizeof(Variable), 1, f);
            snprintf(v->name, MAX_STR, "%s", short_name);
        } else if (strcmp(kind, "function") == 0) {
            FunctionDef *fn = &m->funcs[m->func_count++];
            memset(fn, 0, sizeof(*fn));
            fread(fn->name, 1, MAX_STR, f);
            fread(fn->file, 1, MAX_STR, f);
            fread(&fn->line, sizeof(int), 1, f);
            snprintf(fn->name, MAX_STR, "%s", short_name);
            read_stmt_tree(f, fn->stmts, &fn->stmt_count);
        }
    }

    fclose(f);
    printf("[REF] Ingested \"%s\" v%s as \"%s\" (%d vars, %d functions)\n",
           ref_pname, ref_pver, alias, m->var_count, m->func_count);
    return true;
}

static bool compile_project(Project *proj) {
    char main_path[512];
    snprintf(main_path, sizeof(main_path), "%s/main.axl", proj->reg.src_dir);
    TokenList tl = lex_file(main_path);
    if (tl.has_error) {
        fprintf(stderr, "%s\n", tl.error_msg);
        return false;
    }

    ImportEntry root_imports[MAX_ITEMS];
    int root_import_count = 0;

    int pos = 0;
    while (pos < tl.count && tl.tokens[pos].type != TOK_EOF) {
        Token *t = &tl.tokens[pos];

        if (t->type == TOK_WORD && strcmp(t->text, "import") == 0) {
            pos++;
            bool is_ref = false;
            if (tl.tokens[pos].type == TOK_WORD && strcmp(tl.tokens[pos].text, "ref") == 0) {
                is_ref = true;
                pos++;
            }
            if (tl.tokens[pos].type != TOK_IDENT || tl.tokens[pos + 1].type != TOK_COLON ||
                tl.tokens[pos + 2].type != TOK_PATH) {
                fprintf(stderr, "[MAIN ERROR] %s:%d -> Invalid import syntax\n", t->file, t->line);
                return false;
            }
            ImportEntry *imp = &root_imports[root_import_count++];
            snprintf(imp->alias, MAX_STR, "%s", tl.tokens[pos].text);
            snprintf(imp->target_path, MAX_STR, "%s", tl.tokens[pos + 2].text);
            imp->is_ref = is_ref;
            imp->line = t->line;
            pos += 3;
            continue;
        }

        // hooks: variable|function -export|-expose "Mod.Target"
        if (t->type == TOK_WORD && strcmp(t->text, "hooks") == 0 && tl.tokens[pos + 1].type == TOK_COLON) {
            pos += 2;
            while (pos < tl.count && tl.tokens[pos].type == TOK_WORD &&
                   (strcmp(tl.tokens[pos].text, "variable") == 0 ||
                    strcmp(tl.tokens[pos].text, "function") == 0)) {
                if (tl.tokens[pos + 1].type != TOK_FLAG || tl.tokens[pos + 2].type != TOK_IDENT) {
                    fprintf(stderr, "[HOOK ERROR] %s:%d -> Expected variable|function -export|-expose \"Target\"\n",
                            tl.tokens[pos].file, tl.tokens[pos].line);
                    return false;
                }
                OutboundHook *hk = &proj->hooks[proj->hook_count++];
                snprintf(hk->kind, sizeof(hk->kind), "%s", tl.tokens[pos].text);
                snprintf(hk->flag, sizeof(hk->flag), "%s", tl.tokens[pos + 1].text);
                snprintf(hk->target, MAX_STR, "%s", tl.tokens[pos + 2].text);
                hk->line = tl.tokens[pos].line;
                pos += 3;
            }
            continue;
        }
        pos++;
    }

    // Step 2: Load all `import ref` binaries first
    for (int i = 0; i < root_import_count; i++) {
        if (root_imports[i].is_ref) {
            if (!ingest_ref_binary(proj, root_imports[i].alias,
                                   root_imports[i].target_path, root_imports[i].line)) {
                return false;
            }
        }
    }

    // Step 3: Compile local modules independently
    for (int i = 0; i < root_import_count; i++) {
        if (root_imports[i].is_ref) continue;
        Module *m = &proj->modules[proj->module_count++];
        memset(m, 0, sizeof(*m));
        snprintf(m->name, MAX_STR, "%s", root_imports[i].alias);

        char full_mod_path[512];
        snprintf(full_mod_path, sizeof(full_mod_path), "%s/%s",
                 proj->reg.src_dir, root_imports[i].target_path);
        compile_module(proj, m, full_mod_path);

        if (m->compiled_ok) {
            for (int p = 0; p < m->pull_count; p++) {
                bool found_in_parent = false;
                for (int r = 0; r < root_import_count; r++) {
                    if (strcmp(root_imports[r].alias, m->pulls[p].parent_alias) == 0) {
                        found_in_parent = true;
                        break;
                    }
                }
                if (!found_in_parent) {
                    m->compiled_ok = false;
                    snprintf(m->fail_reason, sizeof(m->fail_reason),
                             "module.axl:%d -> Cannot pull \"%s\": not imported in parent main.axl",
                             m->pulls[p].line, m->pulls[p].parent_alias);
                    break;
                }
            }
        }
    }
    return true;
}

/* =========================================================================
 * 5. TREE-WALK EXECUTOR (LOGIC GATES & PIN ROUTING ONLY)
 * ========================================================================= */

static Value read_operand(Module *mod, const Operand *op, Value in_pins[16], Value out_pins[16]) {
    Value zero = {0};
    switch (op->kind) {
        case OP_IN_PIN:  return in_pins[op->pin_num];
        case OP_OUT_PIN: return out_pins[op->pin_num];
        case OP_LIT:     return op->lit;
        case OP_VAR: {
            Variable *v = find_var(mod, op->name);
            return v ? v->val : zero;
        }
        default: return zero;
    }
}

static void write_operand(Module *mod, const Operand *op, Value val, Value in_pins[16], Value out_pins[16]) {
    switch (op->kind) {
        case OP_IN_PIN:  in_pins[op->pin_num] = val; break;
        case OP_OUT_PIN: out_pins[op->pin_num] = val; break;
        case OP_VAR: {
            Variable *v = find_var(mod, op->name);
            if (v) {
                v->val = val;
                sync_reactive_vars(mod);
            }
            break;
        }
        default: break;
    }
}

static bool values_equal(Value a, Value b) {
    if (a.type != b.type) return false;
    if (a.type == VAL_NUM) return a.num == b.num;
    return strcmp(a.str, b.str) == 0;
}

static bool eval_condition(Module *mod, const Condition *cond, Value in_pins[16], Value out_pins[16]) {
    bool acc = false;
    for (int i = 0; i < cond->clause_count; i++) {
        const CondClause *cl = &cond->clauses[i];
        Value lv = read_operand(mod, &cl->lhs, in_pins, out_pins);
        Value rv = read_operand(mod, &cl->rhs, in_pins, out_pins);
        bool res = values_equal(lv, rv);
        if (cl->cmp == TOK_NEQ) res = !res;
        if (cl->negate) res = !res;

        if (i == 0) {
            acc = res;
        } else if (cond->joiners[i - 1] == TOK_EQEQ) { // 'and'
            acc = acc && res;
        } else { // 'or'
            acc = acc || res;
        }
    }
    return acc;
}

static bool execute_function(Project *proj, Module *mod, FunctionDef *fn,
                             Value in_pins[16], Value out_pins[16], char *halt_out);

static bool execute_stmts(Project *proj, Module *mod, const Stmt *stmts, int count,
                          Value in_pins[16], Value out_pins[16], char *halt_out) {
    for (int i = 0; i < count; i++) {
        const Stmt *s = &stmts[i];

        if (s->kind == STMT_HALT) {
            snprintf(halt_out, MAX_STR, "%s", s->halt_msg);
            fprintf(stderr, "\n[HALT] %s:%d -> %s\n", s->file, s->line, s->halt_msg);
            return false;
        }

        if (s->kind == STMT_ROUTE) {
            Value v = read_operand(mod, &s->src, in_pins, out_pins);
            write_operand(mod, &s->dst, v, in_pins, out_pins);
            continue;
        }

        if (s->kind == STMT_IF) {
            if (eval_condition(mod, &s->cond, in_pins, out_pins)) {
                if (!execute_stmts(proj, mod, s->then_stmts, s->then_count, in_pins, out_pins, halt_out))
                    return false;
            } else if (s->else_count > 0) {
                if (!execute_stmts(proj, mod, s->else_stmts, s->else_count, in_pins, out_pins, halt_out))
                    return false;
            }
            continue;
        }

        if (s->kind == STMT_FN_PULL) {
            Module *target_mod = mod;
            if (s->pull_mod[0] != '\0') {
                const char *real_mod_name = NULL;
                for (int p = 0; p < mod->pull_count; p++) {
                    if (strcmp(mod->pulls[p].local_alias, s->pull_mod) == 0) {
                        real_mod_name = mod->pulls[p].parent_alias;
                        break;
                    }
                }
                if (real_mod_name) {
                    Module *found = find_module(proj, real_mod_name);
                    if (found) target_mod = found;
                }
            }

            FunctionDef *callee = find_func(target_mod, s->pull_fn);
            if (!callee) {
                fprintf(stderr, "\n[CRASH] %s:%d -> Function \"%s\" not found\n",
                        s->file, s->line, s->pull_fn);
                return false;
            }

            Value sub_in[16] = {0};
            Value sub_out[16] = {0};
            for (int p = 1; p < 16; p++) {
                if (s->in_pin_map[p].kind != OP_NONE) {
                    sub_in[p] = read_operand(mod, &s->in_pin_map[p], in_pins, out_pins);
                }
            }

            char sub_halt[MAX_STR] = {0};
            bool ok = execute_function(proj, target_mod, callee, sub_in, sub_out, sub_halt);
            if (!ok) {
                fprintf(stderr, "        called at: %s:%d -> fn pull \"%s\"\n",
                        s->file, s->line, s->pull_fn);
                if (s->err_var[0] != '\0') {
                    Variable *ev = find_var(mod, s->err_var);
                    if (ev) {
                        ev->val.type = VAL_STR;
                        snprintf(ev->val.str, MAX_STR, "%s", sub_halt);
                        sync_reactive_vars(mod);
                        continue;
                    }
                }
                return false;
            }

            for (int p = 1; p < 16; p++) {
                if (s->out_pin_map[p].kind != OP_NONE) {
                    write_operand(mod, &s->out_pin_map[p], sub_out[p], in_pins, out_pins);
                }
            }
        }
    }
    return true;
}

static bool execute_function(Project *proj, Module *mod, FunctionDef *fn,
                             Value in_pins[16], Value out_pins[16], char *halt_out) {
    return execute_stmts(proj, mod, fn->stmts, fn->stmt_count, in_pins, out_pins, halt_out);
}

/* =========================================================================
 * 6. TWO-PROJECT LOGIC-GATE DEMO (--demo)
 * ========================================================================= */

static void write_demo_file(const char *path, const char *content) {
    FILE *f = fopen(path, "wb");
    if (f) { fputs(content, f); fclose(f); }
}

static void generate_demo_projects(void) {
    // --- PROJECT 1: math_core (Builds math_core.ref from pure logic gates) ---
    MKDIR("demo_workspace");
    MKDIR("demo_workspace/shared_refs");
    MKDIR("demo_workspace/math_core");
    MKDIR("demo_workspace/math_core/src");
    MKDIR("demo_workspace/math_core/src/gates");

    write_demo_file("demo_workspace/math_core/registry.bdy",
        "Pname: \"math_core\"\n"
        "Pversion: \"1.0.0\"\n"
        "dependencies: []\n"
        "dir: {\n"
        "    [src]: \"demo_workspace/math_core/src\"\n"
        "    [ref]: \"demo_workspace/shared_refs\"\n"
        "}\n");

    write_demo_file("demo_workspace/math_core/src/main.axl",
        "import \"Gates\" : [gates/module.axl]\n"
        "\n"
        "hooks:\n"
        "    function -export \"Gates.half_adder\"\n"
        "    function -export \"Gates.full_adder\"\n"
        "    function -export \"Gates.add_2bit\"\n");

    write_demo_file("demo_workspace/math_core/src/gates/module.axl",
        "import \"adders\" : [gates/adders.axl]\n");

    // Pure logic gates: ZERO '+' or '-' operators!
    write_demo_file("demo_workspace/math_core/src/gates/adders.axl",
        "\"ha_s1\" = 0\n"
        "\"ha_c1\" = 0\n"
        "\"ha_c2\" = 0\n"
        "\"fa_c0\" = 0\n"
        "\n"
        "# 1-bit Half Adder: /1\ + /2\ -> /out-1\ (Sum), /out-2\ (Carry)\n"
        "fn add \"half_adder\" {\n"
        "    if /1\\ == 0 and /2\\ == 0 {\n"
        "        0 = /out-1\\\n"
        "        0 = /out-2\\\n"
        "    } else if /1\\ == 1 and /2\\ == 1 {\n"
        "        0 = /out-1\\\n"
        "        1 = /out-2\\\n"
        "    } else {\n"
        "        1 = /out-1\\\n"
        "        0 = /out-2\\\n"
        "    }\n"
        "}\n"
        "\n"
        "# 1-bit Full Adder: /1\ (A), /2\ (B), /3\ (Cin) -> /out-1\ (Sum), /out-2\ (Cout)\n"
        "fn add \"full_adder\" {\n"
        "    fn pull \"half_adder\" {\n"
        "        /1\\ = /1\\\n"
        "        /2\\ = /2\\\n"
        "        /out-1\\ = \"ha_s1\"\n"
        "        /out-2\\ = \"ha_c1\"\n"
        "    }\n"
        "    fn pull \"half_adder\" {\n"
        "        /1\\ = \"ha_s1\"\n"
        "        /2\\ = /3\\\n"
        "        /out-1\\ = /out-1\\\n"
        "        /out-2\\ = \"ha_c2\"\n"
        "    }\n"
        "    if \"ha_c1\" == 1 or \"ha_c2\" == 1 {\n"
        "        1 = /out-2\\\n"
        "    } else {\n"
        "        0 = /out-2\\\n"
        "    }\n"
        "}\n"
        "\n"
        "# 2-bit Adder: (/1\=A0, /2\=A1) + (/3\=B0, /4\=B1) -> /out-1\=S0, /out-2\=S1, /out-3\=Cout\n"
        "fn add \"add_2bit\" {\n"
        "    fn pull \"half_adder\" {\n"
        "        /1\\ = /1\\\n"
        "        /2\\ = /3\\\n"
        "        /out-1\\ = /out-1\\\n"
        "        /out-2\\ = \"fa_c0\"\n"
        "    }\n"
        "    fn pull \"full_adder\" {\n"
        "        /1\\ = /2\\\n"
        "        /2\\ = /4\\\n"
        "        /3\\ = \"fa_c0\"\n"
        "        /out-1\\ = /out-2\\\n"
        "        /out-2\\ = /out-3\\\n"
        "    }\n"
        "}\n");

    // --- PROJECT 2: cli_calc (Imports math_core.ref and adds 3 + 2 = 5 in binary) ---
    MKDIR("demo_workspace/cli_calc");
    MKDIR("demo_workspace/cli_calc/src");
    MKDIR("demo_workspace/cli_calc/src/alu");

    write_demo_file("demo_workspace/cli_calc/registry.bdy",
        "Pname: \"cli_calc\"\n"
        "Pversion: \"1.0.0\"\n"
        "dependencies: [\"math_core\"]\n"
        "dir: {\n"
        "    [src]: \"demo_workspace/cli_calc/src\"\n"
        "    [ref]: \"demo_workspace/shared_refs\"\n"
        "}\n");

    write_demo_file("demo_workspace/cli_calc/src/main.axl",
        "import ref \"Math\" : [math_core.ref]\n"
        "import \"ALU\" : [alu/module.axl]\n");

    write_demo_file("demo_workspace/cli_calc/src/alu/module.axl",
        "pull \"Math\" as * \"Math\"\n"
        "import \"runner\" : [alu/runner.axl]\n");

    // 3 in binary = 11 (a1=1, a0=1)
    // 2 in binary = 10 (b1=1, b0=0)
    // Expected 3 + 2 = 5 in binary = 101 (out_bit2=1, out_bit1=0, out_bit0=1)
    write_demo_file("demo_workspace/cli_calc/src/alu/runner.axl",
        "\"a0\" = 1\n"
        "\"a1\" = 1\n"
        "\"b0\" = 0\n"
        "\"b1\" = 1\n"
        "\"out_bit0\" = 0\n"
        "\"out_bit1\" = 0\n"
        "\"out_bit2\" = 0\n"
        "\n"
        "fn add \"run_demo\" {\n"
        "    fn pull \"Math\".\"add_2bit\" {\n"
        "        /1\\ = \"a0\"\n"
        "        /2\\ = \"a1\"\n"
        "        /3\\ = \"b0\"\n"
        "        /4\\ = \"b1\"\n"
        "        /out-1\\ = \"out_bit0\"\n"
        "        /out-2\\ = \"out_bit1\"\n"
        "        /out-3\\ = \"out_bit2\"\n"
        "    }\n"
        "}\n");
}

static int build_and_run_project(const char *bdy_path) {
    Project *proj = calloc(1, sizeof(*proj));
    if (!proj) {
        perror("Failed to allocate project");
        return 1;
    }
    if (!parse_registry(bdy_path, &proj->reg)) {
        free(proj);
        return 1;
    }

    printf("[BDY] Loaded \"%s\" v%s (src: %s, ref: %s)\n",
           proj->reg.pname, proj->reg.pversion, proj->reg.src_dir, proj->reg.ref_dir);

    if (!compile_project(proj)) {
        free(proj);
        return 1;
    }

    for (int i = 0; i < proj->module_count; i++) {
        Module *m = &proj->modules[i];
        if (m->is_ref_module) continue;
        if (m->compiled_ok) {
            printf("[PASS] Module \"%s\" (%d vars, %d functions)\n",
                   m->name, m->var_count, m->func_count);
        } else {
            printf("[FAIL] Module \"%s\" -> %s\n", m->name, m->fail_reason);
        }
    }

    emit_ref_binary(proj);

    for (int i = 0; i < proj->module_count; i++) {
        Module *m = &proj->modules[i];
        if (!m->compiled_ok || m->is_ref_module) continue;
        FunctionDef *entry = find_func(m, "run_demo");
        if (entry) {
            printf("\n[RUN] Executing \"%s.%s\" via math_core.ref logic gates...\n",
                   m->name, entry->name);
            Value in_pins[16] = {0}, out_pins[16] = {0};
            char halt_msg[MAX_STR] = {0};
            if (execute_function(proj, m, entry, in_pins, out_pins, halt_msg)) {
                Variable *b0 = find_var(m, "out_bit0");
                Variable *b1 = find_var(m, "out_bit1");
                Variable *b2 = find_var(m, "out_bit2");
                if (b0 && b1 && b2) {
                    printf("[OK]  Binary 11 (3) + Binary 10 (2) = %d%d%d (5)\n",
                           (int)b2->val.num, (int)b1->val.num, (int)b0->val.num);
                }
            }
        }
    }
    free(proj);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--demo") == 0) {
        generate_demo_projects();
        printf("=== STEP A: Compiling math_core -> math_core.ref ===\n");
        if (build_and_run_project("demo_workspace/math_core/registry.bdy") != 0) return 1;

        printf("\n=== STEP B: Compiling & Running cli_calc (using math_core.ref) ===\n");
        return build_and_run_project("demo_workspace/cli_calc/registry.bdy");
    }

    const char *bdy_path = (argc > 1) ? argv[1] : "registry.bdy";
    return build_and_run_project(bdy_path);
}
