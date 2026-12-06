// The text fixture (tools/lumacore/texts_fixture_test.py, N-4002): one function per rule of the proof that a
// `const char *` parameter is read during the call only (instrument.py TextUses, gen_types.py prove_text_in).
#pragma once
#include <cstdarg>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include "nebula_format.h"

extern const char* sTxKept;

// Keeps its name (as NameObj does): a member initializer.
struct TxName {
    const char* name;
    TxName(const char* pName);
};

class TxBase {
public:
    virtual ~TxBase();
    virtual int look(const char* pText);  // read here and in every override: `in`
    virtual int keep(const char* pText);  // read here, kept by TxKeeper's override
    virtual int pure(const char* pText) = 0;
};

// Declares pure() again, still pure: an override no row has, between TxBase and TxDeep.
class TxMid : public TxBase {
public:
    int pure(const char* pText) override = 0;
};

class TxKeeper : public TxMid {
public:
    const char* kept;
    int look(const char* pText) override;
    int keep(const char* pText) override;
    int pure(const char* pText) override;  // keeps it
};

int txLen(const char* pText);
int txCompare(const char* pA, const char* pB);
int txFirst(const char* pText);
int txDeref(const char* pText);
int txTest(const char* pText);
int txLoop(const char* pText);
void txCopy(char* pOut, const char* pText);
void txFormat(char* pOut, const char* pText);
int txCalls(const char* pText);
void txKeep(const char* pText);
void txCallsKeeper(const char* pText);
bool txStaticLocal(const char* pText);
const char* txReturn(const char* pText);
int txStrchr(const char* pText);
void txStrchrKept(const char* pText);
int txAddress(const char* pText);
int txLambda(const char* pText);
bool txCast(const char* pText);
int txPointer(const char* pText, int (*pFn)(const char*));
int txRecursive(const char* pText, int n);
int txMutualA(const char* pText, int n);
int txMutualB(const char* pText, int n);
int txKeepsA(const char* pText, int n);
int txKeepsB(const char* pText, int n);
bool txMakesName(const char* pText);
int txLook(TxBase* pBase, const char* pText);
int txKeepThrough(TxBase* pBase, const char* pText);
int txPure(TxBase* pBase, const char* pText);
int txSum(int n, ...);
int txGivesToDots(const char* pText);
int txLog(const char* pFormat, ...);
void txKeepDots(int n, ...);
void txGivesToKeepDots(const char* pText);
int txVRead(const char* pFormat, va_list args);
int txFormatted(const char* pFormat, ...);
int txUsesFormatted(const char* pText);
void txVKeep(va_list args);
void txKeepFormatted(int n, ...);
void txGivesToKeepFormatted(const char* pText);
int txCopyList(int n, ...);
int txGivesToCopyList(const char* pText);
void txListAddress(int n, ...);
int txNebulaFormat(const char* pText);
int txNebulaFormatList(const char* pFormat, va_list args);

// A class template's members (as MR::NameIndexOf's): no row; the proof follows each instance's body, where the template
// argument's function is known.
struct TxKeyRead {
    static int hash(const char* pText) { return *pText; }
};
template < class Key >
struct TxIndex {
    const char* kept = nullptr;
    int find(const char* pText) const { return Key::hash(pText); }
    void keep(const char* pText) { kept = pText; }
};
int txIndexFind(const char* pText);
void txIndexKeep(const char* pText);
void txLateCopy(const char* pText);
void txBranch(const char* pText, bool b);
int txList(const char* pText);
void txInsideKept(const char* pText);
int txInsideRead(const char* pText);
int txOwnLook(TxKeeper* pKeeper, const char* pText);
int txTwo(const char* pRead, const char* pKept);

// Defined in a header, so no row: the proof follows into them (a static one is named by the unit that sees it).
static inline int txHeaderCompare(const char* pA, const char* pB) { return strcmp(pA, pB); }
inline void txHeaderKeep(const char* pText) { sTxKept = pText; }
int txUsesHeaderRead(const char* pText);
void txUsesHeaderKeep(const char* pText);
// strstr reads its second text and points into its first.
int txSubstring(const char* pText, const char* pPart);

// An override defined in a header (no row) that keeps the text: a call through the base may reach it.
class TxShown {
public:
    virtual ~TxShown();
    virtual int show(const char* pText);
};

class TxShownKeeper : public TxShown {
public:
    int show(const char* pText) override {
        sTxKept = pText;
        return 1;
    }
};

int txShow(TxShown* pShown, const char* pText);

// N-1093: host tables named as the game's are (nebula_game_api.h, luma_service_provider.h): a function pointer the proof
// knows reads its text (asset_find, copy_text), and one it does not (asset_keep).
struct NebulaHostServices {
    void* user;
    int (*asset_find)(void* user, const char* path, void* entry);
    int (*asset_keep)(void* user, const char* path);
};
struct LumaServiceKernel {
    int (*copy_text)(const void* mod, const char* text, char* out, unsigned long long cap, unsigned long long* length);
    void (*report)(const void* mod, const char* where, unsigned code, const char* const* args, unsigned arg_count);
    void (*unknown_mod)(const char* where);
};
