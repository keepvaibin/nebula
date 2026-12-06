// The text fixture: which `const char *` parameters are `in` (see texts_fixture.hpp); texts_fixture_test.py holds the
// expected marks.
#include "texts_fixture.hpp"

const char* sTxKept = nullptr;

// Read: a C library reader, a character, a test.
int txLen(const char* pText) { return (int)strlen(pText); }
int txCompare(const char* pA, const char* pB) { return strcmp(pA, pB) == 0; }
int txFirst(const char* pText) { return pText[0]; }
int txDeref(const char* pText) { return *pText; }
int txTest(const char* pText) { return pText != nullptr && *pText != 0; }

// A local copy, moved along: read.
int txLoop(const char* pText) {
    int n = 0;
    for (const char* p = pText; *p != 0; ++p) {
        n++;
    }
    return n;
}

// Copied out, formatted: read (pOut is no text: it is written).
void txCopy(char* pOut, const char* pText) { strcpy(pOut, pText); }
void txFormat(char* pOut, const char* pText) { snprintf(pOut, 16, "%s", pText); }

// Given to a function that reads it: read.
int txCalls(const char* pText) { return txLen(pText); }

// Kept in a global, and given to the function that keeps it.
void txKeep(const char* pText) { sTxKept = pText; }
void txCallsKeeper(const char* pText) { txKeep(pText); }

// Kept in a static local.
bool txStaticLocal(const char* pText) {
    static const char* sSeen = pText;
    return sSeen != nullptr;
}

// Returned: the caller may keep it.
const char* txReturn(const char* pText) { return pText; }

// strchr's result points into the text: read here, kept there.
int txStrchr(const char* pText) {
    const char* dot = strchr(pText, '.');
    return dot != nullptr ? (int)(dot - pText) : -1;
}
void txStrchrKept(const char* pText) { sTxKept = strchr(pText, '.'); }

// Its address taken; captured by a lambda; cast to a number; given to a call through a function pointer.
int txAddress(const char* pText) {
    const char** pp = &pText;
    return **pp;
}
int txLambda(const char* pText) {
    auto first = [pText] { return (int)*pText; };
    return first();
}
bool txCast(const char* pText) { return (unsigned long long)pText != 0; }
int txPointer(const char* pText, int (*pFn)(const char*)) { return pFn(pText); }

// A cycle of calls that only reads: read.
int txRecursive(const char* pText, int n) { return n > 0 ? txRecursive(pText, n - 1) : *pText; }
int txMutualA(const char* pText, int n) { return n > 0 ? txMutualB(pText, n - 1) : *pText; }
int txMutualB(const char* pText, int n) { return n > 0 ? txMutualA(pText, n - 1) : *pText; }
// A cycle where one keeps: both keep.
int txKeepsA(const char* pText, int n) { return n > 0 ? txKeepsB(pText, n - 1) : *pText; }
int txKeepsB(const char* pText, int n) {
    sTxKept = pText;
    return n > 0 ? txKeepsA(pText, n - 1) : 0;
}

// A member initializer keeps it; a constructor that keeps it.
TxName::TxName(const char* pName) : name(pName) {}
bool txMakesName(const char* pText) {
    TxName made(pText);
    return made.name != nullptr;
}

TxBase::~TxBase() {}
int TxBase::look(const char* pText) { return *pText; }
int TxBase::keep(const char* pText) { return *pText; }
int TxKeeper::look(const char* pText) { return pText[1]; }
int TxKeeper::keep(const char* pText) {
    kept = pText;
    return 0;
}
int TxKeeper::pure(const char* pText) {
    kept = pText;
    return 1;
}

// Through a virtual function: every override counts, at every level.
int txLook(TxBase* pBase, const char* pText) { return pBase->look(pText); }
int txKeepThrough(TxBase* pBase, const char* pText) { return pBase->keep(pText); }
int txPure(TxBase* pBase, const char* pText) { return pBase->pure(pText); }
int txOwnLook(TxKeeper* pKeeper, const char* pText) { return pKeeper->look(pText); }

// Past a variadic function's named parameters: let out. A variadic function's own: not marked.
int txSum(int n, ...) {
    va_list args;
    va_start(args, n);
    int sum = 0;
    for (int i = 0; i < n; i++) {
        sum += va_arg(args, int);
    }
    va_end(args);
    return sum;
}
int txGivesToDots(const char* pText) { return txSum(1, pText); }

// A game variadic function's `...`: its va_list read one value at a time (a pointer followed as a text is), or handed to
// a va_list parameter (a va_list sibling's); copied with va_copy; its address taken.
void txKeepDots(int n, ...) {
    va_list args;
    va_start(args, n);
    sTxKept = va_arg(args, const char*);
    va_end(args);
}
void txGivesToKeepDots(const char* pText) { txKeepDots(1, pText); }
int txVRead(const char* pFormat, va_list args) {
    char line[32];
    return vsnprintf(line, sizeof(line), pFormat, args);
}
int txFormatted(const char* pFormat, ...) {
    va_list args;
    va_start(args, pFormat);
    const int n = txVRead(pFormat, args);
    va_end(args);
    return n;
}
int txUsesFormatted(const char* pText) { return txFormatted("%s", pText); }
void txVKeep(va_list args) { sTxKept = va_arg(args, const char*); }
void txKeepFormatted(int n, ...) {
    va_list args;
    va_start(args, n);
    txVKeep(args);
    va_end(args);
}
void txGivesToKeepFormatted(const char* pText) { txKeepFormatted(1, pText); }
int txCopyList(int n, ...) {
    va_list args, again;
    va_start(args, n);
    va_copy(again, args);
    const char* first = va_arg(again, const char*);
    va_end(again);
    va_end(args);
    return n > 0 ? first[0] : 0;
}
int txGivesToCopyList(const char* pText) { return txCopyList(1, pText); }
// The game module's own C library (gen_types.py TEXT_READERS): read.
int txNebulaFormat(const char* pText) {
    char line[16];
    return nebula_snprintf(line, sizeof(line), "%s", pText);
}
int txNebulaFormatList(const char* pFormat, va_list args) {
    char line[16];
    return nebula_vsnprintf(line, sizeof(line), pFormat, args);
}
int txIndexFind(const char* pText) {
    const TxIndex< TxKeyRead > index;
    return index.find(pText);
}
void txIndexKeep(const char* pText) {
    TxIndex< TxKeyRead > index;
    index.keep(pText);
}
va_list* sTxList = nullptr;
void txListAddress(int n, ...) {
    va_list args;
    va_start(args, n);
    sTxList = &args;
    va_end(args);
}
int txLog(const char* pFormat, ...) {
    char line[32];
    va_list args;
    va_start(args, pFormat);
    int n = vsnprintf(line, sizeof(line), pFormat, args);
    va_end(args);
    return n;
}

// A copy made after its use in a loop: the copy's first use keeps it.
void txLateCopy(const char* pText) {
    const char* last = "none";
    for (int i = 0; i < 2; i++) {
        sTxKept = last;
        last = pText;
    }
}

// Kept through ?:; kept in an initializer list.
void txBranch(const char* pText, bool b) { sTxKept = b ? pText : "other"; }
int txList(const char* pText) {
    const char* list[] = {pText};
    return list[0][0];
}

// An address inside the text: kept, or read.
void txInsideKept(const char* pText) { sTxKept = &pText[1]; }
int txInsideRead(const char* pText) { return (int)strlen(&pText[1]); }

// Two texts: one read, one kept.
int txTwo(const char* pRead, const char* pKept) {
    sTxKept = pKept;
    return *pRead;
}

int txUsesHeaderRead(const char* pText) { return txHeaderCompare(pText, "a"); }
void txUsesHeaderKeep(const char* pText) { txHeaderKeep(pText); }
int txSubstring(const char* pText, const char* pPart) { return strstr(pText, pPart) != nullptr; }

TxShown::~TxShown() {}
int TxShown::show(const char* pText) { return *pText; }
int txShow(TxShown* pShown, const char* pText) { return pShown->show(pText); }

// N-1093: a number read with no end pointer (read), and with one (kept: the end points into the text).
unsigned long txNumber(const char* pText) { return strtoul(pText, nullptr, 16); }
unsigned long txNumberEnd(const char* pText, char** pEnd) { return strtoul(pText, pEnd, 16); }
// A lambda given straight to a standard algorithm (read as this function's), and one kept in a local (let out).
int txFindIf(const char* pText) {
    const int values[] = {1, 2, 3};
    return (int)(std::find_if(values, values + 3, [&](int v) { return v == pText[0]; }) - values);
}
int txLambdaLocal(const char* pText) {
    auto same = [&](int v) { return v == pText[0]; };
    const int values[] = {1, 2, 3};
    return (int)(std::find_if(values, values + 3, same) - values);
}
// A host table's function pointer that reads the text, and one no rule names.
int txHostFind(const NebulaHostServices* pHost, const char* pPath) { return pHost->asset_find(pHost->user, pPath, nullptr); }
int txHostKeep(const NebulaHostServices* pHost, const char* pPath) { return pHost->asset_keep(pHost->user, pPath); }
int txKernelCopy(const LumaServiceKernel* pKernel, const char* pText) {
    char out[16];
    return pKernel->copy_text(nullptr, pText, out, sizeof(out), nullptr);
}

void txKernelReport(const LumaServiceKernel* pKernel, const char* pWhere) {
    pKernel->report(nullptr, pWhere, 1u, nullptr, 0u);
}

void txKernelUnknown(const LumaServiceKernel* pKernel, const char* pWhere) {
    pKernel->unknown_mod(pWhere);
}
