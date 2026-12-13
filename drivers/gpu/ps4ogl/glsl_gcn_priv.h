/*
 * PROJECT:     LiberNT Sony PS4 OpenGL ICD
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Internal AST, Preprocessor, Parser, and GCN 1.1 codegen types for glsl_gcn.
 */

#ifndef PS4OGL_GLSL_GCN_PRIV_H
#define PS4OGL_GLSL_GCN_PRIV_H

#include "glsl_gcn.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Arena Allocator (zero-leak AST memory)
 * ============================================================================ */

typedef struct _GLSL_ARENA_CHUNK
{
    struct _GLSL_ARENA_CHUNK *next;
    size_t used;
    size_t cap;
    uint8_t data[1];
} GLSL_ARENA_CHUNK;

typedef struct _GLSL_ARENA
{
    GLSL_ARENA_CHUNK *head;
} GLSL_ARENA;

void  glsl_arena_free(GLSL_ARENA *a);

/* ============================================================================
 * GLSL Type System
 * ============================================================================ */

#define GLSL_MAX_STRUCTS        32u
#define GLSL_MAX_STRUCT_FIELDS  24u
#define GLSL_MAX_PARAMS         16u

typedef struct _GLSL_TYPE
{
    uint8_t  base;        /* GLSL_BASE_TYPE */
    uint8_t  rows;        /* 1..4 (vector len or matrix row count) */
    uint8_t  cols;        /* 1..4 (1 for scalar/vec, 2..4 for mat) */
    uint8_t  sampler_dim; /* GLSL_SAMPLER_DIM */
    uint16_t array_len;   /* 0 = non-array, >= 1 = array length */
    int16_t  struct_idx;  /* >= 0 if base == GLSL_BT_STRUCT */
    uint8_t  is_flat;     /* 1 if 'flat' qualifier */
    uint8_t  is_nopersp;  /* 1 if 'noperspective' qualifier */
    uint8_t  is_unsized_array;
} GLSL_TYPE;

static inline int
glsl_same_value_type(const GLSL_TYPE *a, const GLSL_TYPE *b)
{
    if (a->base != b->base || a->array_len != b->array_len ||
        a->is_unsized_array != b->is_unsized_array)
        return 0;
    if (a->base == GLSL_BT_STRUCT)
        return a->struct_idx == b->struct_idx;
    if (a->base == GLSL_BT_SAMPLER)
        return a->sampler_dim == b->sampler_dim;
    return a->rows == b->rows && a->cols == b->cols;
}

typedef struct _GLSL_STRUCT_FIELD
{
    char      name[64];
    GLSL_TYPE type;
} GLSL_STRUCT_FIELD;

typedef struct _GLSL_STRUCT_DEF
{
    char              name[64];
    GLSL_STRUCT_FIELD fields[GLSL_MAX_STRUCT_FIELDS];
    uint32_t          field_count;
} GLSL_STRUCT_DEF;

static inline GLSL_TYPE glsl_type_make(GLSL_BASE_TYPE b, uint8_t rows, uint8_t cols)
{
    GLSL_TYPE t;
    memset(&t, 0, sizeof(t));
    t.base = (uint8_t)b;
    t.rows = rows;
    t.cols = cols;
    t.struct_idx = -1;
    return t;
}

static inline GLSL_TYPE glsl_type_void(void)  { return glsl_type_make(GLSL_BT_VOID, 0, 0); }
static inline GLSL_TYPE glsl_type_float(void) { return glsl_type_make(GLSL_BT_FLOAT, 1, 1); }
static inline GLSL_TYPE glsl_type_int(void)   { return glsl_type_make(GLSL_BT_INT, 1, 1); }
static inline GLSL_TYPE glsl_type_uint(void)  { return glsl_type_make(GLSL_BT_UINT, 1, 1); }
static inline GLSL_TYPE glsl_type_bool(void)  { return glsl_type_make(GLSL_BT_BOOL, 1, 1); }
static inline GLSL_TYPE glsl_type_vec(GLSL_BASE_TYPE b, uint8_t n) { return glsl_type_make(b, n, 1); }
static inline GLSL_TYPE glsl_type_mat(uint8_t c, uint8_t r) { return glsl_type_make(GLSL_BT_FLOAT, r, c); }

/* ============================================================================
 * AST Definitions
 * ============================================================================ */

typedef enum _GLSL_STORAGE
{
    GLSL_STOR_NONE = 0,
    GLSL_STOR_CONST = 1,
    GLSL_STOR_UNIFORM = 2,
    GLSL_STOR_IN = 3,       /* attribute / in / varying(FS) */
    GLSL_STOR_OUT = 4,      /* out / varying(VS) */
    GLSL_STOR_INOUT = 5,
    GLSL_STOR_VARYING = 6   /* GLSL 1.10-1.20 varying (in for FS, out for VS) */
} GLSL_STORAGE;

typedef enum _AST_KIND
{
    AST_NONE = 0,
    /* Expressions */
    AST_LIT_FLOAT,
    AST_LIT_INT,
    AST_LIT_UINT,
    AST_LIT_BOOL,
    AST_IDENT,
    AST_UNARY,
    AST_BINARY,
    AST_TERNARY,
    AST_ASSIGN,
    AST_CALL,
    AST_FIELD,
    AST_INDEX,
    AST_INCDEC,
    AST_ARRAY_CTOR,
    /* Statements */
    AST_BLOCK,
    AST_VAR_DECL,
    AST_EXPR_STMT,
    AST_IF,
    AST_FOR,
    AST_WHILE,
    AST_DO_WHILE,
    AST_SWITCH,
    AST_CASE,
    AST_BREAK,
    AST_CONTINUE,
    AST_RETURN,
    AST_DISCARD,
    /* Top-level */
    AST_FUNC_DEF,
    AST_INTERFACE_BLOCK,
    AST_UNIT
} AST_KIND;

typedef enum _AST_OP
{
    OP_NONE = 0,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,
    OP_NEG, OP_POS, OP_LNOT, OP_BNOT,
    OP_BAND, OP_BOR, OP_BXOR, OP_SHL, OP_SHR,
    OP_LAND, OP_LOR, OP_LXOR,
    OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE,
    OP_ASSIGN, OP_ADD_ASSIGN, OP_SUB_ASSIGN, OP_MUL_ASSIGN, OP_DIV_ASSIGN, OP_MOD_ASSIGN,
    OP_BAND_ASSIGN, OP_BOR_ASSIGN, OP_BXOR_ASSIGN, OP_SHL_ASSIGN, OP_SHR_ASSIGN,
    OP_PRE_INC, OP_PRE_DEC, OP_POST_INC, OP_POST_DEC,
    OP_COMMA
} AST_OP;

typedef struct _AST_NODE AST_NODE;

typedef struct _AST_LIST
{
    AST_NODE **items;
    uint32_t   count;
    uint32_t   cap;
} AST_LIST;

typedef struct _AST_PARAM
{
    char         name[64];
    GLSL_TYPE    type;
    GLSL_STORAGE dir; /* IN, OUT, INOUT */
    uint8_t      is_const;
} AST_PARAM;

typedef struct _AST_BLOCK_FIELD
{
    char      name[64];
    GLSL_TYPE type;
    int       location;
} AST_BLOCK_FIELD;

struct _AST_NODE
{
    AST_KIND kind;
    uint32_t line;
    union
    {
        float    fval;
        int32_t  ival;
        uint32_t uval;
        int      bval;
        struct { char *name; } ident;
        struct { AST_OP op; AST_NODE *operand; } unary;
        struct { AST_OP op; AST_NODE *lhs; AST_NODE *rhs; } binary;
        struct { AST_NODE *cond; AST_NODE *then_e; AST_NODE *else_e; } ternary;
        struct { AST_OP op; AST_NODE *lhs; AST_NODE *rhs; } assign;
        struct {
            char     *name;
            GLSL_TYPE ctor_type;
            int       is_type_ctor;
            AST_LIST  args;
        } call;
        struct { AST_NODE *base; char *field; } field;
        struct { AST_NODE *base; AST_NODE *index; } index;
        struct { AST_OP op; AST_NODE *operand; } incdec;
        struct { GLSL_TYPE elem_type; uint16_t count; AST_LIST args; } array_ctor;
        struct { AST_LIST stmts; } block;
        struct {
            char        *name;
            GLSL_TYPE    type;
            GLSL_STORAGE storage;
            int          location; /* -1 if unspecified */
            int          binding;  /* -1 if unspecified */
            AST_NODE    *init;
            AST_NODE    *next_decl; /* for multi-declarator lists */
        } var_decl;
        struct { AST_NODE *expr; } expr_stmt;
        struct { AST_NODE *cond; AST_NODE *then_s; AST_NODE *else_s; } if_stmt;
        struct { AST_NODE *init; AST_NODE *cond; AST_NODE *step; AST_NODE *body; } for_stmt;
        struct { AST_NODE *cond; AST_NODE *body; } while_stmt;
        struct { AST_NODE *expr; AST_LIST cases; } switch_stmt;
        struct { int is_default; int32_t val; AST_LIST stmts; } case_stmt;
        struct { AST_NODE *expr; } ret_stmt;
        struct {
            char      *name;
            GLSL_TYPE  ret_type;
            AST_PARAM  params[GLSL_MAX_PARAMS];
            uint32_t   param_count;
            AST_NODE  *body; /* NULL for prototype */
        } func_def;
        struct {
            char            block_name[64];
            char            inst_name[64];
            GLSL_STORAGE    storage; /* UNIFORM, IN, OUT */
            int             binding; /* -1 if unspecified */
            int             location;
            AST_BLOCK_FIELD *fields;
            uint32_t        field_count;
        } iface_block;
        struct { AST_LIST decls; } unit;
    } u;
};

typedef struct _GLSL_PARSE_UNIT
{
    AST_NODE       *root;
    GLSL_STRUCT_DEF structs[GLSL_MAX_STRUCTS];
    uint32_t        struct_count;
    int             version;
    int             failed;
    char            error[256];
} GLSL_PARSE_UNIT;

/* Entry point in glsl_gcn_parse.c */
int glsl_parse_shader(GLSL_ARENA *arena, const char *src, int is_fragment, GLSL_PARSE_UNIT *out);

/* Utility helpers shared between parse and codegen */
uint32_t glsl_type_slots(const GLSL_PARSE_UNIT *u, const GLSL_TYPE *t);
uint32_t glsl_type_to_gl_enum(const GLSL_TYPE *t);

#endif /* PS4OGL_GLSL_GCN_PRIV_H */
