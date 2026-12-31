/* The scripts' interpreter, without a call for every word read.

   The original game ran its scripts compiled into the program; here they
   are walked node by node, some 20 000 to 40 000 a frame, and in
   ai_common.c each node costs three to five calls through tables. This
   loop does the common operations in place -- constants, variables,
   comparisons, arithmetic, assignments, jumps -- on the same stacks, to
   the same bytes, and hands everything else to the engine's functions.
   The build with SCRIPTS_VERIFIE does each of them both ways and
   compares (ref/outils_tmp/scripts.sh). */
#include "../ai.h"
#include "../handle.h"
#include "../gameobject.h"
#include "../world.h"
#include <string.h>

void AI_EvalType_GetInt(int32_t* src, int32_t* dest);
void AI_EvalType_GetVector(Vec3* src, Vec3* dest);

/* AI_gast_Keywords, by index */
enum {
    K_NOTHING_3 = 3, K_NOTHING_4, K_ULTRA = 6, K_AFFECT = 18, K_PLUS_AFFECT, K_MINUS_AFFECT, K_INC, K_DEC, K_NOT = 25, K_NEG, K_EQUAL = 27, K_GREATEQ, K_LESSEQ, K_GREAT, K_LESS, K_DIFFERENT,
    K_MINUS, K_PLUS, K_MUL, K_OROP = 40, K_ANDOP, K_JUMP = 51, K_JUMPFALSE, K_JUMPTRUE, K_JUMPFALSESP, K_JUMPTRUESP, K_VECAFFECT = 58
};
/* AI_gast_Categs, by index */
enum { C_TYPE = 0, C_KEYWORD, C_FUNCTION, C_FIELD, C_LOCALVAR, C_LOCALARRAY, C_GLOBALVAR = 8, C_GLOBALARRAY, C_GLOBALARRAY2 };

static uint32_t words, vectors;     /* the types copied as one word, as three */
static int state;                   /* 1 usable, -1 the tables are not the ones expected */
static int boolType;

static void look_at_the_tables(void)
{
    static const struct { int index, id; } expected[] = {
        { K_AFFECT, 0x898 }, { K_PLUS_AFFECT, 0x899 }, { K_MINUS_AFFECT, 0x89A }, { K_INC, 0x89B }, { K_DEC, 0x89C }, { K_NOT, 0x89F }, { K_NEG, 0x8A0 }, { K_ULTRA, 0x806 }, { K_VECAFFECT, 0x960 },
        { K_EQUAL, 0x8A1 }, { K_GREATEQ, 0x8A2 },
        { K_LESSEQ, 0x8A3 }, { K_GREAT, 0x8A4 }, { K_LESS, 0x8A5 }, { K_DIFFERENT, 0x8A6 }, { K_MINUS, 0x8A7 },
        { K_PLUS, 0x8A8 }, { K_MUL, 0x8A9 }, { K_OROP, 0x8AE }, { K_ANDOP, 0x8AF }, { K_JUMP, 0x8FC },
        { K_JUMPFALSE, 0x8FD }, { K_JUMPTRUE, 0x8FE }, { K_JUMPFALSESP, 0x900 }, { K_JUMPTRUESP, 0x901 } };
    unsigned i;

    state = 1;
    for (i = 0; i < sizeof(expected) / sizeof(expected[0]); i++)
        if (AI_gast_Keywords[expected[i].index].funcid != expected[i].id)
            state = -1;
    if (AI_gast_Categs[C_TYPE].funcid != 1 || AI_gast_Categs[C_KEYWORD].funcid != 2 || AI_gast_Categs[C_FUNCTION].funcid != 3
        || AI_gast_Categs[C_LOCALARRAY].funcid != 6 || AI_gast_Categs[C_GLOBALARRAY].funcid != 0x15 || AI_gast_Categs[C_GLOBALARRAY2].funcid != 0x16
        || (void*)AI_gast_Keywords[K_NOTHING_3].funcptr != (void*)AI_dum || (void*)AI_gast_Keywords[K_NOTHING_4].funcptr != (void*)AI_dum
        || AI_gast_Categs[C_LOCALVAR].funcid != 5 || AI_gast_Categs[C_GLOBALVAR].funcid != 0x14)
        state = -1;
    for (i = 0; i < 23; i++)
    {
        if ((void*)AI_gast_Types[i].funcptr == (void*)AI_EvalType_GetInt) words |= 1u << i;
        if ((void*)AI_gast_Types[i].funcptr == (void*)AI_EvalType_GetVector) vectors |= 1u << i;
    }
    boolType = AI_gaw_EnumLink[32];
    if (!(words >> boolType & 1))
        state = -1;
}

static inline __attribute__((always_inline)) int32_t bits(float f) { int32_t i; memcpy(&i, &f, 4); return i; }

/* While a script runs in here, the tops of its two stacks and the object it
   speaks of are kept in registers. SAVE puts them where the rest of the
   engine looks for them, LOAD takes them back. */
#define SAVE() (AI_gul_SizeGlobalStack = (int)(slot - AI_gac_GlobalStack), AI_gul_SizeGlobalVarStack = (int)(top - AI_gast_GlobalVarStruct), \
                AI_gpst_CurrentInstanceUltra = instance, AI_gpst_CurrentUltra = object)
#define LOAD() (slot = &AI_gac_GlobalStack[AI_gul_SizeGlobalStack], top = &AI_gast_GlobalVarStruct[AI_gul_SizeGlobalVarStack], \
                instance = AI_gpst_CurrentInstanceUltra, object = AI_gpst_CurrentUltra, \
                ownInstance = AI_gpst_CurrentInstance, ownObject = AI_gpst_CurrentGameObject)

/* Each operation goes straight to the next one's code (GO) or leaves the
   word, with nothing touched, to the engine's function (OUT). */
#ifdef SCRIPTS_VERIFIE
#define GO(to) do { node = (to); SAVE(); return node; } while (0)
#define OUT    return NULL
#else
#define GO(to) do { node = (to); __builtin_prefetch(node + 8); goto *categories[(unsigned char)node->category]; } while (0)
#define OUT    goto outside
#endif

#define PUSH(from, kind, address) do { \
    char* const from_ = (from); char* const address_ = (address); const int kind_ = (kind); \
    if (oneWord >> kind_ & 1) *(int32_t*)slot = *(int32_t*)from_; \
    else if (threeWords >> kind_ & 1) *(Vec3*)slot = *(Vec3*)from_; \
    else { SAVE(); AI_gast_Types[kind_].funcptr(from_, slot); } \
    ++top; \
    top->type = (int16_t)kind_; \
    top->ptr = address_ ? address_ : slot; \
    slot += 32; } while (0)

/* two operands become one word, in the lower one's slot */
#define RESULT(value, kind) do { \
    const int32_t value_ = (value); \
    slot -= 32; --top; \
    *(int32_t*)(slot - 32) = value_; \
    top->type = (int16_t)(kind); \
    top->ptr = slot - 32; } while (0)

#define OPERANDS const int tr = top->type, tl = top[-1].type; char* const pr = top->ptr; char* const pl = top[-1].ptr;

/* the comparisons read through the type's own function: only where that is
   a plain word */
#define COMPARE(op) { OPERANDS int r; \
    if (!(oneWord >> tr & oneWord >> tl & 1)) OUT; \
    if (tr == tl) r = tl == 2 ? *(float*)pl op *(float*)pr : *(int32_t*)pl op *(int32_t*)pr; \
    else if (tl == 2) r = *(float*)pl op (float)*(int32_t*)pr; \
    else if (tl == 1) OUT; \
    else r = *(int32_t*)pl op *(int32_t*)pr; \
    RESULT(r, boolean); GO(node + 1); }

#define ARITHMETIC(op) { OPERANDS \
    if (tl != 2 && tr != 2) RESULT(*(int32_t*)pl op *(int32_t*)pr, 1); \
    else RESULT(bits((tl == 2 ? *(float*)pl : (float)*(int32_t*)pl) op (tr == 2 ? *(float*)pr : (float)*(int32_t*)pr)), 2); \
    GO(node + 1); }

#define ASSIGN(expression) { OPERANDS \
    if (tr != tl && tl == 1) OUT; \
    slot -= 64; top -= 2; \
    expression; GO(node + 1); }

/* Runs the script from this node to its end; in the check build, one word,
   or NULL with nothing touched for one that is not done here. */
#ifdef SCRIPTS_VERIFIE
static tAINode* in_place(tAINode* node)
#else
static tAINode* walk(tAINode* node, tAINode** jumpNode)
#endif
{
    static const void* const categories[256] = {
        [0 ... 255] = &&outside, [C_TYPE] = &&type, [C_KEYWORD] = &&keyword, [C_LOCALVAR] = &&localVar, [C_GLOBALVAR] = &&globalVar,
        [C_LOCALARRAY] = &&localArray, [C_GLOBALARRAY] = &&globalArray, [C_GLOBALARRAY2] = &&globalArray2, [31] = &&end };
    static const void* const keywords[128] = {
        [0 ... 127] = &&outside, [K_NOTHING_3] = &&nothing, [K_NOTHING_4] = &&nothing, [K_ULTRA] = &&ultra,
        [K_AFFECT] = &&affect, [K_PLUS_AFFECT] = &&plusAffect, [K_MINUS_AFFECT] = &&minusAffect, [K_INC] = &&step, [K_DEC] = &&step,
        [K_NOT] = &&negate, [K_NEG] = &&negate, [K_EQUAL] = &&equal, [K_GREATEQ] = &&greatEq, [K_LESSEQ] = &&lessEq, [K_GREAT] = &&great,
        [K_LESS] = &&less, [K_DIFFERENT] = &&different, [K_MINUS] = &&minus, [K_PLUS] = &&plus, [K_MUL] = &&mul, [K_OROP] = &&orOp,
        [K_ANDOP] = &&andOp, [K_JUMP] = &&jump, [K_JUMPFALSE] = &&jumpFalse, [K_JUMPTRUE] = &&jumpTrue, [K_JUMPFALSESP] = &&jumpFalseSp,
        [K_JUMPTRUESP] = &&jumpTrueSp, [K_VECAFFECT] = &&vecAffect };
    const uint32_t oneWord = words, threeWords = vectors;
    const int boolean = boolType;
    char* slot;                 /* the first free one */
    tVarStackElem* top;         /* the last one taken */
    struct sAI *instance, *ownInstance;
    tGameObjectMain *object, *ownObject;

    LOAD();
    goto *categories[(unsigned char)node->category];

type:
    PUSH((char*)node, node->val2, NULL);
    GO(node + 1);

localVar:
    {
        char* const var = &AI_gast_LocalVarStack[AI_gul_SizeLocalStack + node->val];
        PUSH(var, node->val2, var);
        GO(node + 1);
    }

globalVar:
    {
        char* const var = (char*)&instance->instanceVarDataCurrent[node->val];
        instance = ownInstance;
        object = ownObject;
        PUSH(var, node->val2, var);
        GO(node + 1);
    }

    /* the index on the stack gives way to the element */
localArray:
globalArray:
    {
        char* data;
        int index;

        if (!(oneWord >> top->type & 1))
            OUT;
        index = *(int32_t*)top->ptr;
        if (node->category == C_LOCALARRAY)
            data = &AI_gast_LocalVarStack[AI_gul_SizeLocalStack + node->val];
        else
        {
            data = (char*)&instance->instanceVarDataCurrent[node->val];
            instance = ownInstance;
            object = ownObject;
        }
        data = &data[AI_gast_Types[node->val2].dataTypeSize * index + 4];
        slot -= 32;
        --top;
        PUSH(data, node->val2, data);
        GO(node + 1);
    }

globalArray2:
    {
        char* data;

        if (!(oneWord >> top->type & oneWord >> top[-1].type & 1))
            OUT;
        data = (char*)&instance->instanceVarDataCurrent[node->val];
        instance = ownInstance;
        object = ownObject;
        data = &data[(*(int32_t*)top->ptr + *((int32_t*)data + 1) * *(int32_t*)top[-1].ptr) * AI_gast_Types[node->val2].dataTypeSize + 8];
        slot -= 64;
        top -= 2;
        PUSH(data, node->val2, data);
        GO(node + 1);
    }

keyword:
    if ((unsigned int)node->val2 > 127)
        OUT;
    goto *keywords[node->val2];

nothing:
    GO(node + 1);
jump:
    GO(&node[node->val]);
jumpFalseSp:
    slot -= 32; --top;
    if (*(int32_t*)slot)
        GO(node + 1);
    GO(&node[node->val]);
jumpTrueSp:
    slot -= 32; --top;
    if (*(int32_t*)slot)
        GO(&node[node->val]);
    GO(node + 1);
jumpFalse:
    top->type = 1; top->ptr = slot - 32;
    if (*(int32_t*)(slot - 32))
        GO(node + 1);
    GO(&node[node->val]);
jumpTrue:
    top->type = 1; top->ptr = slot - 32;
    if (*(int32_t*)(slot - 32))
        GO(&node[node->val]);
    GO(node + 1);

ultra:
    slot -= 32; --top;
    object = (tGameObjectMain*)HDL_p_Pointer(*(uint32_t*)slot);
    if (object == (tGameObjectMain*)WOR_gst_Universe.univAIInstance)
    {
        object = NULL;
        instance = WOR_gst_Universe.univAIInstance;
    }
    else
        instance = object->extended ? object->extended->AIInstance : NULL;
    GO(node + 1);

negate:
    {
        const int kind = top->type;
        int32_t r;

        if (!(oneWord >> kind & 1))
            OUT;
        r = *(int32_t*)top->ptr;
        if (node->val2 == K_NOT)
            r = kind == 2 ? *(float*)&r == 0.0f ? 0x3F800000 : 0 : r != 0 ? 0 : 255;
        else
            r = kind == 2 ? r ^ (int32_t)0x80000000 : -r;
        top->ptr = slot - 32;
        *(int32_t*)(slot - 32) = r;
        GO(node + 1);
    }

step:
    {
        const int kind = top->type;
        char* const at = top->ptr;

        if (!(oneWord >> kind & 1))
            OUT;
        slot -= 32; --top;
        if (kind == 2)
            *(float*)at = node->val2 == K_INC ? *(float*)at + 1.0f : *(float*)at - 1.0f;
        else
            *(int32_t*)at += node->val2 == K_INC ? 1 : -1;
        GO(node + 1);
    }

vecAffect:
    *(Vec3*)top[-1].ptr = *(Vec3*)(slot - 32);
    slot -= 64; top -= 2;
    GO(node + 1);

affect:      ASSIGN(*(int32_t*)pl = tr != tl && tl == 2 ? bits((float)*(int32_t*)pr) : *(int32_t*)pr)
plusAffect:  ASSIGN(if (tl == 2) *(float*)pl = *(float*)pl + (tr == 2 ? *(float*)pr : (float)*(int32_t*)pr); else *(int32_t*)pl += *(int32_t*)pr)
minusAffect: ASSIGN(if (tl == 2) *(float*)pl = *(float*)pl - (tr == 2 ? *(float*)pr : (float)*(int32_t*)pr); else *(int32_t*)pl -= *(int32_t*)pr)
minus:       ARITHMETIC(-)
plus:        ARITHMETIC(+)
mul:         ARITHMETIC(*)
orOp:        { OPERANDS if (tl == 2 || tr == 2) OUT; RESULT(*(int32_t*)pl | *(int32_t*)pr, 1); GO(node + 1); }
andOp:       { OPERANDS if (tl == 2 || tr == 2) OUT; RESULT(*(int32_t*)pl & *(int32_t*)pr, 1); GO(node + 1); }
equal:       COMPARE(==)
greatEq:     COMPARE(>=)
lessEq:      COMPARE(<=)
great:       COMPARE(>)
less:        COMPARE(<)
different:   COMPARE(!=)

#ifdef SCRIPTS_VERIFIE
outside:
end:
    return NULL;
#else
outside:
    SAVE();
    AI_gppst_CurrentJumpNode = jumpNode;
    node = node->category == C_FUNCTION ? AI_gast_Functions[node->val2].funcptr(node) : AI_gast_Categs[node->category].funcptr(node);
    if ((uintptr_t)node < 7)
        return node;
    LOAD();
    GO(node);
end:
    SAVE();
    return node;
#endif
}

/* ---- the same, with a note on each word ------------------------------- */

/* What is to be done for a word, noted in the one byte of it that nothing reads: AI_ResolveAllFctRef and
   AI_ReleaseStringConsts look at its bit 2 on a function's first word, DbgBreakPoint sets its bit 1, and that is all. So a
   word leads straight to its code instead of through two tables, and one that starts a common run of words leads to code for
   the whole run. The words after it keep their own notes: a jump into the middle finds them as ever. The note is made the
   first time a word is run, from the kinds of that word and the next ones, which never change once loaded, and it goes when
   they do. Nothing else of the word is written, and nothing is kept elsewhere. */
enum {
    N_NONE, N_OUTSIDE, N_FUNCTION, N_END, N_CONST, N_CONST_ANY, N_LOCAL, N_LOCAL_ANY, N_GLOBAL, N_GLOBAL_ANY, N_LOCAL_ARRAY, N_GLOBAL_ARRAY,
    N_GLOBAL_ARRAY2, N_NOTHING, N_ULTRA, N_AFFECT, N_PLUS_AFFECT, N_MINUS_AFFECT, N_STEP, N_NEGATE, N_EQUAL, N_GREATEQ, N_LESSEQ, N_GREAT, N_LESS,
    N_DIFFERENT, N_MINUS, N_PLUS, N_MUL, N_OROP, N_ANDOP, N_JUMP, N_JUMPFALSE, N_JUMPTRUE, N_JUMPFALSESP, N_JUMPTRUESP, N_VECAFFECT,
    /* runs: L a local variable, G one of the object's, C a constant; I compared as they are, F as floats */
    N_IF_LC_I, N_IF_LL_I, N_IF_LG_I, N_IF_GC_I, N_IF_GL_I, N_IF_GG_I, N_IF_LC_F, N_IF_LL_F, N_IF_LG_F, N_IF_GC_F, N_IF_GL_F, N_IF_GG_F,
    N_SET_LC, N_SET_LL, N_SET_LG, N_SET_GC, N_SET_GL, N_SET_GG, N_TEST_L, N_TEST_G, N_OF_C, N_OF_L, N_OF_G, N_COUNT
};
#define NOTE(n) (((n) & 0x3E) << 2 | ((n) & 1))     /* bits 1 and 2 are the engine's */
typedef char tNotesFit[N_COUNT <= 64 ? 1 : -1];

#define IS_WORD(node) ((unsigned)(node)->val2 < 32 && (words >> (node)->val2 & 1))
#define IS_KEY(node, first, last) ((node)->category == C_KEYWORD && (node)->val2 >= (first) && (node)->val2 <= (last))

static int note_of(const tAINode* node)
{
    static const unsigned char keywordNotes[64] = {
        [K_NOTHING_3] = N_NOTHING, [K_NOTHING_4] = N_NOTHING, [K_ULTRA] = N_ULTRA, [K_AFFECT] = N_AFFECT, [K_PLUS_AFFECT] = N_PLUS_AFFECT,
        [K_MINUS_AFFECT] = N_MINUS_AFFECT, [K_INC] = N_STEP, [K_DEC] = N_STEP, [K_NOT] = N_NEGATE, [K_NEG] = N_NEGATE, [K_EQUAL] = N_EQUAL,
        [K_GREATEQ] = N_GREATEQ, [K_LESSEQ] = N_LESSEQ, [K_GREAT] = N_GREAT, [K_LESS] = N_LESS, [K_DIFFERENT] = N_DIFFERENT, [K_MINUS] = N_MINUS,
        [K_PLUS] = N_PLUS, [K_MUL] = N_MUL, [K_OROP] = N_OROP, [K_ANDOP] = N_ANDOP, [K_JUMP] = N_JUMP, [K_JUMPFALSE] = N_JUMPFALSE,
        [K_JUMPTRUE] = N_JUMPTRUE, [K_JUMPFALSESP] = N_JUMPFALSESP, [K_JUMPTRUESP] = N_JUMPTRUESP, [K_VECAFFECT] = N_VECAFFECT };
    const int category = (unsigned char)node->category, kind = node->val2;
    const int from = category == C_LOCALVAR ? 0 : category == C_GLOBALVAR ? 1 : category == C_TYPE ? 2 : 3;

    /* A run never goes past the word that ends the function: none of its words but the last is looked over. */
    if (from < 3 && IS_WORD(node))
    {
        const tAINode* const second = node + 1;
        const int then = second->category == C_LOCALVAR ? 1 : second->category == C_GLOBALVAR ? 2 : second->category == C_TYPE ? 0 : 3;

        if (IS_KEY(second, K_ULTRA, K_ULTRA) && second[1].category == C_GLOBALVAR && IS_WORD(second + 1))
            return from == 2 ? N_OF_C : from == 0 ? N_OF_L : N_OF_G;
        if (from < 2 && IS_KEY(second, K_JUMPFALSESP, K_JUMPTRUESP))
            return N_TEST_L + from;
        if (from < 2 && then < 3 && IS_WORD(second))
        {
            const int other = second->val2;

            if (IS_KEY(second + 1, K_EQUAL, K_DIFFERENT) && IS_KEY(second + 2, K_JUMPFALSESP, K_JUMPTRUESP))
            {
                /* COMPARE's own cases */
                if (kind == 2 && other == 2)
                    return N_IF_LC_F + from * 3 + then;
                if (kind == other || kind != 1 && kind != 2)
                    return N_IF_LC_I + from * 3 + then;
            }
            /* and ASSIGN's, where the word goes over as it is */
            if (IS_KEY(second + 1, K_AFFECT, K_AFFECT) && (kind == other || kind != 1 && kind != 2))
                return N_SET_LC + from * 3 + then;
        }
    }
    switch (category)
    {
    case C_TYPE: return IS_WORD(node) ? N_CONST : N_CONST_ANY;
    case C_LOCALVAR: return IS_WORD(node) ? N_LOCAL : N_LOCAL_ANY;
    case C_GLOBALVAR: return IS_WORD(node) ? N_GLOBAL : N_GLOBAL_ANY;
    case C_LOCALARRAY: return N_LOCAL_ARRAY;
    case C_GLOBALARRAY: return N_GLOBAL_ARRAY;
    case C_GLOBALARRAY2: return N_GLOBAL_ARRAY2;
    case C_KEYWORD: return kind >= 0 && kind < 64 && keywordNotes[kind] ? keywordNotes[kind] : N_OUTSIDE;
    case C_FUNCTION: return N_FUNCTION;
    case 31: return N_END;
    default: return N_OUTSIDE;
    }
}

/* What a comparison accepts: bit 0 less, 1 equal, 2 greater, 3 not to be compared (a float that is no number). */
static const unsigned char accepts[64] = { [K_EQUAL] = 2, [K_GREATEQ] = 6, [K_LESSEQ] = 3, [K_GREAT] = 4, [K_LESS] = 1, [K_DIFFERENT] = 13 };

#undef GO
#undef OUT
#undef LOAD
#define LOAD() (slot = &AI_gac_GlobalStack[AI_gul_SizeGlobalStack], top = &AI_gast_GlobalVarStruct[AI_gul_SizeGlobalVarStack], \
                instance = AI_gpst_CurrentInstanceUltra, object = AI_gpst_CurrentUltra, locals = &AI_gast_LocalVarStack[AI_gul_SizeLocalStack], \
                ownInstance = AI_gpst_CurrentInstance, ownObject = AI_gpst_CurrentGameObject)
#ifdef SCRIPTS_VERIFIE
#define GO(to) do { node = (to); SAVE(); return node; } while (0)
#define OUT    return NULL
#else
#define GO(to) do { node = (to); __builtin_prefetch(node + 8); goto *codes[(unsigned char)node->flags]; } while (0)
#define OUT    goto outside
#endif

#define PUSH_WORD(value, address) do { \
    const int32_t word_ = (value); \
    ++top; \
    *(int32_t*)slot = word_; \
    top->type = node->val2; \
    top->ptr = (address); \
    slot += 32; } while (0)

/* The words of a run, in their order. One of the object's variables is that of the object named just before, if any, and
   the script speaks of its own object again after it. */
#define AT_L(n) (locals + (n)->val)
#define AT_G(n) ((char*)&instance->instanceVarDataCurrent[(n)->val]); instance = ownInstance; object = ownObject
#define AT_C(n) ((char*)&(n)->val)
#define ORDER_I(a, b) ((a) < (b) ? 1 : (a) == (b) ? 2 : 4)
#define ORDER_F(a, b) ((a) < (b) ? 1 : (a) == (b) ? 2 : (a) > (b) ? 4 : 8)
#define IF(A, B, type, ORDER) { \
    const char* const a_ = AT_##A(node); \
    const char* const b_ = AT_##B(node + 1); \
    const int yes = (accepts[node[2].val2] & ORDER(*(type*)a_, *(type*)b_)) != 0; \
    GO(yes == (node[3].val2 == K_JUMPTRUESP) ? &node[3 + node[3].val] : node + 4); }
#define SET(A, B) { \
    char* const a_ = AT_##A(node); \
    const char* const b_ = AT_##B(node + 1); \
    *(int32_t*)a_ = *(int32_t*)b_; \
    GO(node + 3); }
#define TEST(A) { \
    const char* const a_ = AT_##A(node); \
    GO((*(int32_t*)a_ != 0) == (node[1].val2 == K_JUMPTRUESP) ? &node[1 + node[1].val] : node + 2); }
#define SPEAK_OF(handle) do { \
    object = (tGameObjectMain*)HDL_p_Pointer(handle); \
    if (object == (tGameObjectMain*)WOR_gst_Universe.univAIInstance) \
    { \
        object = NULL; \
        instance = WOR_gst_Universe.univAIInstance; \
    } \
    else \
        instance = object->extended ? object->extended->AIInstance : NULL; } while (0)
#define OF(A) { \
    const char* const a_ = AT_##A(node); \
    char* var; \
    SPEAK_OF(*(uint32_t*)a_); \
    node += 2; \
    var = AT_G(node); \
    PUSH_WORD(*(int32_t*)var, var); \
    GO(node + 1); }

#ifdef SCRIPTS_VERIFIE
static tAINode* in_place_noted(tAINode* node)
#else
static tAINode* walk_noted(tAINode* node, tAINode** jumpNode)
#endif
{
#define E(n, label) [NOTE(n)] = &&label, [NOTE(n) | 2] = &&label, [NOTE(n) | 4] = &&label, [NOTE(n) | 6] = &&label
    static const void* const codes[256] = {
        [0 ... 255] = &&outside, E(N_NONE, none), E(N_FUNCTION, function), E(N_END, end), E(N_CONST, constant), E(N_CONST_ANY, constantAny),
        E(N_LOCAL, local), E(N_LOCAL_ANY, localAny), E(N_GLOBAL, global), E(N_GLOBAL_ANY, globalAny), E(N_LOCAL_ARRAY, localArray),
        E(N_GLOBAL_ARRAY, globalArray), E(N_GLOBAL_ARRAY2, globalArray2), E(N_NOTHING, nothing), E(N_ULTRA, ultra), E(N_AFFECT, affect),
        E(N_PLUS_AFFECT, plusAffect), E(N_MINUS_AFFECT, minusAffect), E(N_STEP, step), E(N_NEGATE, negate), E(N_EQUAL, equal),
        E(N_GREATEQ, greatEq), E(N_LESSEQ, lessEq), E(N_GREAT, great), E(N_LESS, less), E(N_DIFFERENT, different), E(N_MINUS, minus),
        E(N_PLUS, plus), E(N_MUL, mul), E(N_OROP, orOp), E(N_ANDOP, andOp), E(N_JUMP, jump), E(N_JUMPFALSE, jumpFalse),
        E(N_JUMPTRUE, jumpTrue), E(N_JUMPFALSESP, jumpFalseSp), E(N_JUMPTRUESP, jumpTrueSp), E(N_VECAFFECT, vecAffect),
        E(N_IF_LC_I, ifLCI), E(N_IF_LL_I, ifLLI), E(N_IF_LG_I, ifLGI), E(N_IF_GC_I, ifGCI), E(N_IF_GL_I, ifGLI), E(N_IF_GG_I, ifGGI),
        E(N_IF_LC_F, ifLCF), E(N_IF_LL_F, ifLLF), E(N_IF_LG_F, ifLGF), E(N_IF_GC_F, ifGCF), E(N_IF_GL_F, ifGLF), E(N_IF_GG_F, ifGGF),
        E(N_SET_LC, setLC), E(N_SET_LL, setLL), E(N_SET_LG, setLG), E(N_SET_GC, setGC), E(N_SET_GL, setGL), E(N_SET_GG, setGG),
        E(N_TEST_L, testL), E(N_TEST_G, testG), E(N_OF_C, ofC), E(N_OF_L, ofL), E(N_OF_G, ofG) };
#undef E
    const uint32_t oneWord = words, threeWords = vectors;
    const int boolean = boolType;
    char* slot;                 /* the first free one */
    tVarStackElem* top;         /* the last one taken */
    char* locals;
    struct sAI *instance, *ownInstance;
    tGameObjectMain *object, *ownObject;

    LOAD();
    goto *codes[(unsigned char)node->flags];

none:
    node->flags = (char)((node->flags & 6) | NOTE(note_of(node)));
    goto *codes[(unsigned char)node->flags];

constant:
    PUSH_WORD(node->val, slot);
    GO(node + 1);
constantAny:
    PUSH((char*)node, node->val2, NULL);
    GO(node + 1);

local:
    {
        char* const var = AT_L(node);
        PUSH_WORD(*(int32_t*)var, var);
        GO(node + 1);
    }
localAny:
    {
        char* const var = AT_L(node);
        PUSH(var, node->val2, var);
        GO(node + 1);
    }

global:
    {
        char* const var = AT_G(node);
        PUSH_WORD(*(int32_t*)var, var);
        GO(node + 1);
    }
globalAny:
    {
        char* const var = AT_G(node);
        PUSH(var, node->val2, var);
        GO(node + 1);
    }

ifLCI: IF(L, C, int32_t, ORDER_I)
ifLLI: IF(L, L, int32_t, ORDER_I)
ifLGI: IF(L, G, int32_t, ORDER_I)
ifGCI: IF(G, C, int32_t, ORDER_I)
ifGLI: IF(G, L, int32_t, ORDER_I)
ifGGI: IF(G, G, int32_t, ORDER_I)
ifLCF: IF(L, C, float, ORDER_F)
ifLLF: IF(L, L, float, ORDER_F)
ifLGF: IF(L, G, float, ORDER_F)
ifGCF: IF(G, C, float, ORDER_F)
ifGLF: IF(G, L, float, ORDER_F)
ifGGF: IF(G, G, float, ORDER_F)
setLC: SET(L, C)
setLL: SET(L, L)
setLG: SET(L, G)
setGC: SET(G, C)
setGL: SET(G, L)
setGG: SET(G, G)
testL: TEST(L)
testG: TEST(G)
ofC:   OF(C)
ofL:   OF(L)
ofG:   OF(G)

    /* the index on the stack gives way to the element */
localArray:
globalArray:
    {
        char* data;
        int index;

        if (!(oneWord >> top->type & 1))
            OUT;
        index = *(int32_t*)top->ptr;
        if (node->category == C_LOCALARRAY)
            data = AT_L(node);
        else
        {
            data = (char*)&instance->instanceVarDataCurrent[node->val];
            instance = ownInstance;
            object = ownObject;
        }
        data = &data[AI_gast_Types[node->val2].dataTypeSize * index + 4];
        slot -= 32;
        --top;
        PUSH(data, node->val2, data);
        GO(node + 1);
    }

globalArray2:
    {
        char* data;

        if (!(oneWord >> top->type & oneWord >> top[-1].type & 1))
            OUT;
        data = (char*)&instance->instanceVarDataCurrent[node->val];
        instance = ownInstance;
        object = ownObject;
        data = &data[(*(int32_t*)top->ptr + *((int32_t*)data + 1) * *(int32_t*)top[-1].ptr) * AI_gast_Types[node->val2].dataTypeSize + 8];
        slot -= 64;
        top -= 2;
        PUSH(data, node->val2, data);
        GO(node + 1);
    }

nothing:
    GO(node + 1);
jump:
    GO(&node[node->val]);
jumpFalseSp:
    slot -= 32; --top;
    if (*(int32_t*)slot)
        GO(node + 1);
    GO(&node[node->val]);
jumpTrueSp:
    slot -= 32; --top;
    if (*(int32_t*)slot)
        GO(&node[node->val]);
    GO(node + 1);
jumpFalse:
    top->type = 1; top->ptr = slot - 32;
    if (*(int32_t*)(slot - 32))
        GO(node + 1);
    GO(&node[node->val]);
jumpTrue:
    top->type = 1; top->ptr = slot - 32;
    if (*(int32_t*)(slot - 32))
        GO(&node[node->val]);
    GO(node + 1);

ultra:
    slot -= 32; --top;
    SPEAK_OF(*(uint32_t*)slot);
    GO(node + 1);

negate:
    {
        const int kind = top->type;
        int32_t r;

        if (!(oneWord >> kind & 1))
            OUT;
        r = *(int32_t*)top->ptr;
        if (node->val2 == K_NOT)
            r = kind == 2 ? *(float*)&r == 0.0f ? 0x3F800000 : 0 : r != 0 ? 0 : 255;
        else
            r = kind == 2 ? r ^ (int32_t)0x80000000 : -r;
        top->ptr = slot - 32;
        *(int32_t*)(slot - 32) = r;
        GO(node + 1);
    }

step:
    {
        const int kind = top->type;
        char* const at = top->ptr;

        if (!(oneWord >> kind & 1))
            OUT;
        slot -= 32; --top;
        if (kind == 2)
            *(float*)at = node->val2 == K_INC ? *(float*)at + 1.0f : *(float*)at - 1.0f;
        else
            *(int32_t*)at += node->val2 == K_INC ? 1 : -1;
        GO(node + 1);
    }

vecAffect:
    *(Vec3*)top[-1].ptr = *(Vec3*)(slot - 32);
    slot -= 64; top -= 2;
    GO(node + 1);

affect:      ASSIGN(*(int32_t*)pl = tr != tl && tl == 2 ? bits((float)*(int32_t*)pr) : *(int32_t*)pr)
plusAffect:  ASSIGN(if (tl == 2) *(float*)pl = *(float*)pl + (tr == 2 ? *(float*)pr : (float)*(int32_t*)pr); else *(int32_t*)pl += *(int32_t*)pr)
minusAffect: ASSIGN(if (tl == 2) *(float*)pl = *(float*)pl - (tr == 2 ? *(float*)pr : (float)*(int32_t*)pr); else *(int32_t*)pl -= *(int32_t*)pr)
minus:       ARITHMETIC(-)
plus:        ARITHMETIC(+)
mul:         ARITHMETIC(*)
orOp:        { OPERANDS if (tl == 2 || tr == 2) OUT; RESULT(*(int32_t*)pl | *(int32_t*)pr, 1); GO(node + 1); }
andOp:       { OPERANDS if (tl == 2 || tr == 2) OUT; RESULT(*(int32_t*)pl & *(int32_t*)pr, 1); GO(node + 1); }
equal:       COMPARE(==)
greatEq:     COMPARE(>=)
lessEq:      COMPARE(<=)
great:       COMPARE(>)
less:        COMPARE(<)
different:   COMPARE(!=)

#ifdef SCRIPTS_VERIFIE
function:
outside:
end:
    return NULL;
#else
function:
    SAVE();
    AI_gppst_CurrentJumpNode = jumpNode;
    node = AI_gast_Functions[node->val2].funcptr(node);
    if ((uintptr_t)node < 7)
        return node;
    LOAD();
    GO(node);
outside:
    SAVE();
    AI_gppst_CurrentJumpNode = jumpNode;
    node = AI_gast_Categs[node->category].funcptr(node);
    if ((uintptr_t)node < 7)
        return node;
    LOAD();
    GO(node);
end:
    SAVE();
    return node;
#endif
}

#ifdef SCRIPTS_VERIFIE
#define TOP      AI_gast_GlobalVarStruct[AI_gul_SizeGlobalVarStack]
#define SLOT(at) (&AI_gac_GlobalStack[at])
void DBG_OutputDebugString(const char* format, ...);
typedef struct { int stack, vars; void *ultra, *instance; char slots[128]; tVarStackElem elems[4]; int32_t target[3]; } tSeen;
static unsigned done, slow, wrong, keyword[128], category[32], function[857];

static void see(tSeen* s, int at, int var, char* target)
{
    s->stack = AI_gul_SizeGlobalStack; s->vars = AI_gul_SizeGlobalVarStack;
    s->ultra = AI_gpst_CurrentUltra; s->instance = AI_gpst_CurrentInstanceUltra;
    memcpy(s->slots, SLOT(at), sizeof(s->slots)); memcpy(s->elems, &AI_gast_GlobalVarStruct[var], sizeof(s->elems));
    if (target) memcpy(s->target, target, sizeof(s->target)); else memset(s->target, 0, sizeof(s->target));
}
static void put_back(const tSeen* s, int at, int var, char* target)
{
    AI_gul_SizeGlobalStack = s->stack; AI_gul_SizeGlobalVarStack = s->vars;
    AI_gpst_CurrentUltra = s->ultra; AI_gpst_CurrentInstanceUltra = s->instance;
    if (target) memcpy(target, s->target, sizeof(s->target));
    memcpy(SLOT(at), s->slots, sizeof(s->slots)); memcpy(&AI_gast_GlobalVarStruct[var], s->elems, sizeof(s->elems));
}
static tAINode* both(tAINode* node)
{
    static tSeen before, mine, theirs; tAINode *a, *b; int i, depth;
    const int at = AI_gul_SizeGlobalStack >= 64 ? AI_gul_SizeGlobalStack - 64 : 0, var = AI_gul_SizeGlobalVarStack >= 1 ? AI_gul_SizeGlobalVarStack - 1 : 0;
    char* const target = node->category != C_KEYWORD ? NULL
        : node->val2 == K_INC || node->val2 == K_DEC ? TOP.ptr
        : node->val2 >= K_AFFECT && node->val2 <= K_MINUS_AFFECT || node->val2 == K_VECAFFECT ? AI_gast_GlobalVarStruct[AI_gul_SizeGlobalVarStack - 1].ptr : NULL;

    see(&before, at, var, target); a = in_place(node);
    if (!a)
    {
        see(&mine, at, var, target);
        if (memcmp(&mine, &before, sizeof(mine)) && wrong++ < 30) DBG_OutputDebugString("SCRIPTS touche avant de renoncer: %d %d\n", node->category, node->val2);
        slow++; if (node->category == C_KEYWORD) keyword[node->val2 & 127]++; else if (node->category == C_FUNCTION) function[node->val2]++; else category[node->category & 31]++;
    }
    else
    {
        see(&mine, at, var, target); put_back(&before, at, var, target);
        b = AI_gast_Categs[node->category].funcptr(node); see(&theirs, at, var, target); done++;
        if ((a != b || memcmp(&mine, &theirs, sizeof(mine))) && wrong++ < 30)
            DBG_OutputDebugString("SCRIPTS difference: categorie %d, mot %d, types %d %d, suite %d, pile %d %d\n", node->category, node->val2, before.elems[0].type, before.elems[1].type, a != b, mine.stack == theirs.stack, memcmp(mine.slots, theirs.slots, 128) != 0);
        return b;
    }
    if ((done + slow) % 2000000 == 0)
    {
        DBG_OutputDebugString("SCRIPTS %u operations comparees, %u differences ; %u par l'ancien chemin\n", done, wrong, slow);
        for (i = 0; i < 128; i++) if (keyword[i] > slow / 60) DBG_OutputDebugString("SCRIPTS ancien: mot %d, %u\n", i, keyword[i]);
        for (i = 0; i < 32; i++) if (category[i] > slow / 60) DBG_OutputDebugString("SCRIPTS ancien: categorie %d, %u\n", i, category[i]);
        for (i = 0; i < 857; i++) if (function[i] > slow / 60) DBG_OutputDebugString("SCRIPTS ancien: fonction %x, %u\n", AI_gast_Functions[i].funcid, function[i]);
    }
    return NULL;
}

/* A noted word, or a run of them, against the engine's own functions, one word after the other. Each place they write is
   put back, and what the stacks hold is compared: all of it for one word, what is still in use for a run. */
static tAINode* both_noted(tAINode* node)
{
    static tSeen before, mine, theirs;
    static struct { char* at; int32_t was[3], theirs[3]; } targets[8];
    static unsigned runs, words_, wrongRuns, kinds[N_COUNT];
    const int at = AI_gul_SizeGlobalStack >= 64 ? AI_gul_SizeGlobalStack - 64 : 0, var = AI_gul_SizeGlobalVarStack >= 1 ? AI_gul_SizeGlobalVarStack - 1 : 0;
    const int note = note_of(node), num = note < N_IF_LC_I ? 1 : note < N_SET_LC ? 4 : note < N_TEST_L ? 3 : note < N_OF_C ? 2 : 3;
    tAINode *a, *b = node;
    int i, bad, targetNum = 0;

    if (note == N_OUTSIDE || note == N_FUNCTION || note == N_END)
        return NULL;
    see(&before, at, var, NULL);
    for (i = 0; i < num; i++)
    {
        char* const target = b->category != C_KEYWORD ? NULL
            : b->val2 == K_INC || b->val2 == K_DEC ? TOP.ptr
            : b->val2 >= K_AFFECT && b->val2 <= K_MINUS_AFFECT || b->val2 == K_VECAFFECT ? AI_gast_GlobalVarStruct[AI_gul_SizeGlobalVarStack - 1].ptr : NULL;

        if (target)
        {
            targets[targetNum].at = target;
            memcpy(targets[targetNum++].was, target, 12);
        }
        b = AI_gast_Categs[b->category].funcptr(b);
    }
    see(&theirs, at, var, NULL);
    for (i = 0; i < targetNum; i++) memcpy(targets[i].theirs, targets[i].at, 12);
    for (i = targetNum - 1; i >= 0; i--) memcpy(targets[i].at, targets[i].was, 12);
    put_back(&before, at, var, NULL);
    a = in_place_noted(node);
    see(&mine, at, var, NULL);
    if (!a)     /* left to the engine: nothing may have been touched */
    {
        if (memcmp(&mine, &before, sizeof(mine)) && wrongRuns++ < 30) DBG_OutputDebugString("MOTS touche avant de renoncer: %d\n", note);
        return NULL;
    }
    bad = a != b || mine.stack != theirs.stack || mine.vars != theirs.vars || mine.ultra != theirs.ultra || mine.instance != theirs.instance;
    if (num == 1)
        bad |= memcmp(&mine, &theirs, sizeof(mine)) != 0;
    else if (!bad)
        bad = memcmp(mine.slots, theirs.slots, mine.stack - at) != 0 || memcmp(mine.elems, theirs.elems, sizeof(mine.elems[0]) * (mine.vars - var + 1)) != 0;
    for (i = 0; i < targetNum; i++) bad |= memcmp(targets[i].theirs, targets[i].at, 12) != 0;
    if (((unsigned char)node->flags & ~6) != NOTE(note)) bad = 1;
    if (bad && wrongRuns++ < 30) DBG_OutputDebugString("MOTS difference: note %d, suite %d, pile %d %d\n", note, a != b, mine.stack, theirs.stack);
    kinds[note]++; words_ += num;
    if (++runs % 2000000 == 0)
    {
        DBG_OutputDebugString("MOTS %u codes compares pour %u mots, %u differences\n", runs, words_, wrongRuns);
        for (i = 0; i < N_COUNT; i++) if (kinds[i] > runs / 200) DBG_OutputDebugString("MOTS note %d : %.1f %%\n", i, 100.0 * kinds[i] / runs);
    }
    return a;
}
#endif

/* The words of a function that has just been read: no note yet. */
void VIT_NewWords(tAINode* nodes, unsigned int num)
{
    unsigned int i;

    for (i = 0; i < num; i++)
        nodes[i].flags &= 6;
}

extern int VIT_gi_Ab;

tAINode* VIT_RunNodes(tAINode** jumpNode)
{
    tAINode* i = *jumpNode;

    if (!state)
        look_at_the_tables();
#ifndef SCRIPTS_VERIFIE
    if (state > 0 && (uintptr_t)i >= 7)
        return VIT_gi_Ab ? walk_noted(i, jumpNode) : walk(i, jumpNode);
#endif
    while ((uintptr_t)i >= 7 && i->category != 31)
    {
        tAINode* next = NULL;

        AI_gppst_CurrentJumpNode = jumpNode;
#ifdef SCRIPTS_VERIFIE
        if (state > 0)
            next = VIT_gi_Ab ? both_noted(i) : NULL;
        if (state > 0 && !next)
            next = both(i);
#endif
        if (!next)
            next = i->category == C_FUNCTION ? AI_gast_Functions[i->val2].funcptr(i) : AI_gast_Categs[i->category].funcptr(i);
        i = next;
    }
    return i;
}
