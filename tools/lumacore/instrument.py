"""instrument.py SOURCE OUTPUT --commands compile_commands.json [--entry FILE] [--root DIR] [--depfile FILE] [--libclang PATH]
instrument.py --check-libclang --compiler COMPILER [--libclang PATH]

Writes OUTPUT: SOURCE with one LUMA_HOOK (or LUMA_TELL, for a constructor or destructor) at the start of every
function it defines. That line is the function's row in LumaCore's name table and the test that sends a hooked call
to its hooks (native/include/luma_hook.h). The build compiles OUTPUT in SOURCE's place; SOURCE is never changed, and
OUTPUT keeps SOURCE's line numbers.

Beside OUTPUT: OUTPUT.rows (name, signature, kind, line of every row), OUTPUT.left (what got no row, and why) and
OUTPUT.globals (the mangled name of every variable with external linkage SOURCE defines: gen_types.py gives a header's
global a row only when some unit defines it), OUTPUT.types (this unit's part of the self-description) and
OUTPUT.texts (N-4002: the text facts of each function with no row this unit sees defined that a text reaches: one
a text is handed to, or one overriding another; gen_types.py's prove_text_in closes over them as over rows) and
OUTPUT.functions (each row's facts, in the rows' order: gen_types.py merges them into luma_functions.json):
  {"name", "signature"}  the row, as OUTPUT.rows has it
  "kind"                 "free", "method", "static", "constructor" or "destructor"
  "owner"                the record's name in the types file; null for a free function, or a record with no name a
                         mod can write (an unnamed namespace's)
  "virtual", "pure", "const"
  "overrides"            for a virtual, each function it overrides directly (clang_getOverriddenCursors), by the
                         name and signature its own row has or would have
  "marks"                one entry per declared parameter (a method's `this` not counted): null, or
                         {"way": "in"|"out"|"inout"|"kept", "count": index|null, "fixed": n|null, "nullable": bool},
                         from the LUMA_ marks (native/petari/include/Game/LumaMarks.hpp) any declaration of it carries

The records, aliases and globals only SOURCE can name (a nerve class, a file's own struct) get their type rows at the end
of OUTPUT (gen_types.py's unit pass), as members of the unit's LumaUnitRows. Each record SOURCE writes declares it a
friend (on the line of its opening brace), so the rows' offsetof and & are the compiler's own, private members too.

NEBULA_LUMA_CACHE: a folder, shared by any number of trees and build folders, where the results are kept by content
(Cache). A SOURCE whose text, command, tool and included headers are those of an earlier run gets that run's results,
the same bytes, without a parse. Flags that only shape the machine code (-march, the speed profile, LTO) are not part
of the command there: what they change for a parse is what the compiler predefines, and an entry holds the value of
every predefined name its files mention. So the two CPU levels of the game module share their entries. Unset or empty:
no cache.

The arguments of SOURCE's own compile command are read from --commands, where the build lists OUTPUT (or --entry).
--root: the folder the names of file-local functions are relative to.

--check-libclang: loads the libclang the row generator would use with COMPILER (beside it, or --libclang) and checks
it has every call the generator makes; prints its path and version, or exits 1 with what was found and what is
needed. The game module's configure runs it once, before any file.
"""
import bisect
import ctypes
import hashlib
import json
import os
import pathlib
import re
import shlex
import subprocess
import sys
import time
import zlib
from ctypes import POINTER, Structure, byref, c_char_p, c_int, c_uint, c_void_p


class CXString(Structure):
    _fields_ = [('data', c_void_p), ('flags', c_uint)]


class CXCursor(Structure):
    _fields_ = [('kind', c_int), ('xdata', c_int), ('data', c_void_p * 3)]


class CXType(Structure):
    _fields_ = [('kind', c_int), ('data', c_void_p * 2)]


class CXSourceLocation(Structure):
    _fields_ = [('ptr', c_void_p * 2), ('int_data', c_uint)]


class CXSourceRange(Structure):
    _fields_ = [('ptr', c_void_p * 2), ('begin', c_uint), ('end', c_uint)]


VISITOR = ctypes.CFUNCTYPE(c_int, CXCursor, CXCursor, c_void_p)
INCLUSION = ctypes.CFUNCTYPE(None, c_void_p, POINTER(CXSourceLocation), c_uint, c_void_p)

# CXCursorKind
K_UNEXPOSED_DECL, K_STRUCT, K_UNION, K_CLASS, K_FUNCTION, K_METHOD, K_NAMESPACE, K_LINKAGE = 1, 2, 3, 4, 8, 21, 22, 23
K_CONSTRUCTOR, K_DESTRUCTOR, K_CONVERSION, K_FUNCTION_TEMPLATE, K_CLASS_TEMPLATE, K_CLASS_PARTIAL = 24, 25, 26, 30, 31, 32
K_TRANSLATION_UNIT, K_COMPOUND, K_VAR = 350, 202, 9
K_MACRO_EXPANSION, K_FRIEND = 502, 603
FUNCTIONS = (K_FUNCTION, K_METHOD, K_CONSTRUCTOR, K_DESTRUCTOR, K_CONVERSION)
SCOPES = (K_UNEXPOSED_DECL, K_STRUCT, K_UNION, K_CLASS, K_NAMESPACE, K_LINKAGE)
# CXTypeKind
T_VOID, T_LVALUE, T_RVALUE = 2, 103, 104
T_UNEXPOSED, T_POINTER, T_BLOCK_POINTER, T_RECORD, T_ENUM, T_TYPEDEF = 1, 101, 102, 105, 106, 107
T_FUNCTION_NO_PROTO, T_FUNCTION_PROTO, T_CONSTANT_ARRAY, T_INCOMPLETE_ARRAY, T_VARIABLE_ARRAY = 110, 111, 112, 114, 115
T_DEPENDENT_ARRAY, T_MEMBER_POINTER, T_ELABORATED, T_ATTRIBUTED = 116, 117, 119, 163
T_FLOAT = 21
# The numbers LumaScript crosses with one width on every system. A count: UChar, Char16, Char32,
# UShort, UInt, ULongLong, SChar, Short, Int, LongLong. A pointee: those, Bool, Float and Double. Never plain char (a
# buffer, or text when const), long, unsigned long, wchar_t (4 bytes on Windows, 8 or 4 elsewhere), long double,
# __int128 or a half.
T_INTEGERS = (5, 6, 7, 8, 9, 11, 14, 16, 17, 19)
T_NUMBERS = T_INTEGERS + (3, 21, 22)
# The parameter marks (Game/LumaMarks.hpp); a way is one of the first four
WAYS = ('LUMA_IN', 'LUMA_OUT', 'LUMA_INOUT', 'LUMA_KEPT')
MARKS = WAYS + ('LUMA_COUNT', 'LUMA_COUNT_FIXED', 'LUMA_NULLABLE')
# CXTranslationUnit_DetailedPreprocessingRecord: the macro expansions, where the parameter marks are
PARSE_OPTIONS = 0x01
# A #define whose own text names a mark (A18M-4): the record keeps only the outermost expansion, so such a mark would
# mark nothing.
DEFINE = re.compile(rb'^[ \t]*#[ \t]*define[ \t]+(\w+)((?:\\\r?\n|[^\n])*)', re.M)
COMMENT = re.compile(rb'//[^\n]*|/\*.*?\*/', re.S)
MARK_WORD = re.compile(rb'\bLUMA_(?:OUT|IN|INOUT|KEPT|COUNT|COUNT_FIXED|NULLABLE)\b')
LINKAGE_INTERNAL, LINKAGE_EXTERNAL = 2, 4
# 1.5's walk of a row's code
K_ENUM_DECL, K_FIELD, K_PARM, K_TYPEDEF, K_NAMESPACE_ALIAS, K_USING_DIRECTIVE, K_USING_DECL, K_TYPE_ALIAS = 5, 6, 10, 20, 33, 34, 35, 36
K_TYPE_REF, K_TEMPLATE_REF, K_NAMESPACE_REF, K_MEMBER_REF, K_OVERLOADED_REF, K_VARIABLE_REF = 43, 45, 46, 47, 49, 50
K_UNEXPOSED_EXPR, K_DECL_REF_EXPR, K_INTEGER_LITERAL, K_FLOATING_LITERAL, K_PAREN = 100, 101, 106, 107, 111
K_UNARY_OPERATOR, K_ARRAY_SUBSCRIPT, K_BINARY, K_COMPOUND_ASSIGN, K_UNARY_EXPR = 112, 113, 114, 115, 136
K_CASE, K_IF, K_ASM, K_MS_ASM, K_STATIC_ASSERT = 203, 205, 215, 229, 602
# Casts whose type is written in them (C style, static, dynamic, reinterpret, const, functional): every child but the
# last (the operand) is that type's; and new.
K_CASTS = (117, 124, 125, 126, 127, 128)
K_NEW = 134
K_CALL = 103  # CXCursor_CallExpr
# 1.5's tables: the canonical types of an array with a size and of a record
T_CONSTANT_ARRAY, T_RECORD = 112, 105
K_MEMBER_REF_EXPR = 102
# The self-description's table keys: a row that begins with a string literal
K_STRING_LITERAL, K_INIT_LIST = 109, 119
# 1.9's variadic check: a call
K_CALL_EXPR = 103
# The needs pass (M2): statements and expressions whose shape says how a pointer is used.
K_CONDITIONAL, K_IF_STMT, K_WHILE, K_DO, K_FOR, K_RETURN, K_CONTINUE, K_BREAK = 116, 205, 207, 208, 209, 214, 210, 211
K_LAMBDA = 144
# CXBinaryOperatorKind and CXUnaryOperatorKind
B_EQ, B_NE, B_LAND, B_LOR, B_ASSIGN = 15, 16, 20, 21, 22
U_DEREF, U_LNOT = 6, 10
# The kernel's own units: their numbers and tables are not the game's data.
KERNEL_PREFIX = 'Game/System/Luma'
SC_STATIC = 3
T_BOOL = 3
T_ENUM_KIND = 106
# Whole numbers (bool and the character types too: a const one may be a constant expression)
T_WHOLE = (3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14, 15, 16, 17, 18, 19)
T_SIGNED, T_UNSIGNED = (13, 14, 16, 17, 18, 19), (4, 5, 6, 7, 8, 9, 10, 11)
# What a number may be read as: the whole numbers but bool, wchar_t and 128 bits; float; double
T_NUMBER_KINDS = T_SIGNED + T_UNSIGNED + (21, 22)


# The oldest libclang with every call the generator makes: clang_getFullyQualifiedName came in LLVM 21.
NEEDED_LLVM = 'LLVM 21 or later'


def libclang_version(lib):
    """The library's own version line (clang_getClangVersion: "clang version 22.1.6 (...)")."""
    version = lib.clang_getClangVersion
    version.restype, version.argtypes = CXString, []
    cstring = lib.clang_getCString
    cstring.restype, cstring.argtypes = c_char_p, [CXString]
    dispose = lib.clang_disposeString
    dispose.restype, dispose.argtypes = None, [CXString]
    text = version()
    said = (cstring(text) or b'').decode('utf-8', 'replace')
    dispose(text)
    return said


def too_old(path, lib):
    """None when the libclang has every call the generator makes, else the one message saying what it is."""
    if hasattr(lib, 'clang_getFullyQualifiedName'):
        return None
    return f'instrument.py: {path} is {libclang_version(lib)}; the row generator needs {NEEDED_LLVM} (clang_getFullyQualifiedName)'


def load(path):
    lib = ctypes.CDLL(path)
    old = too_old(path, lib)
    if old:
        sys.exit(old)

    def fn(name, result, *args):
        f = getattr(lib, name)
        f.restype, f.argtypes = result, list(args)
        return f

    api = type('Api', (), {})()
    api.createIndex = fn('clang_createIndex', c_void_p, c_int, c_int)
    api.parse = fn('clang_parseTranslationUnit2FullArgv', c_int, c_void_p, c_char_p, POINTER(c_char_p), c_int, c_void_p,
                   c_uint, c_uint, POINTER(c_void_p))
    api.numDiagnostics = fn('clang_getNumDiagnostics', c_uint, c_void_p)
    api.diagnostic = fn('clang_getDiagnostic', c_void_p, c_void_p, c_uint)
    api.severity = fn('clang_getDiagnosticSeverity', c_int, c_void_p)
    api.formatDiagnostic = fn('clang_formatDiagnostic', CXString, c_void_p, c_uint)
    api.cursor = fn('clang_getTranslationUnitCursor', CXCursor, c_void_p)
    api.visit = fn('clang_visitChildren', c_uint, CXCursor, VISITOR, c_void_p)
    api.location = fn('clang_getCursorLocation', CXSourceLocation, CXCursor)
    api.extent = fn('clang_getCursorExtent', CXSourceRange, CXCursor)
    api.rangeStart = fn('clang_getRangeStart', CXSourceLocation, CXSourceRange)
    api.rangeEnd = fn('clang_getRangeEnd', CXSourceLocation, CXSourceRange)
    api.inMain = fn('clang_Location_isFromMainFile', c_int, CXSourceLocation)
    api.inSystem = fn('clang_Location_isInSystemHeader', c_int, CXSourceLocation)
    api.expansion = fn('clang_getExpansionLocation', None, CXSourceLocation, POINTER(c_void_p), POINTER(c_uint),
                       POINTER(c_uint), POINTER(c_uint))
    api.spellingLocation = fn('clang_getSpellingLocation', None, CXSourceLocation, POINTER(c_void_p), POINTER(c_uint),
                              POINTER(c_uint), POINTER(c_uint))
    api.isDefinition = fn('clang_isCursorDefinition', c_uint, CXCursor)
    api.spelling = fn('clang_getCursorSpelling', CXString, CXCursor)
    api.cstring = fn('clang_getCString', c_char_p, CXString)
    api.dispose = fn('clang_disposeString', None, CXString)
    api.type = fn('clang_getCursorType', CXType, CXCursor)
    api.typeSpelling = fn('clang_getTypeSpelling', CXString, CXType)
    api.resultType = fn('clang_getResultType', CXType, CXType)
    api.numArgs = fn('clang_Cursor_getNumArguments', c_int, CXCursor)
    api.argument = fn('clang_Cursor_getArgument', CXCursor, CXCursor, c_uint)
    api.argType = fn('clang_getArgType', CXType, CXType, c_uint)
    api.variadic = fn('clang_isFunctionTypeVariadic', c_uint, CXType)
    api.semanticParent = fn('clang_getCursorSemanticParent', CXCursor, CXCursor)
    api.isStatic = fn('clang_CXXMethod_isStatic', c_uint, CXCursor)
    api.isConst = fn('clang_CXXMethod_isConst', c_uint, CXCursor)
    api.linkage = fn('clang_getCursorLinkage', c_int, CXCursor)
    api.mangling = fn('clang_Cursor_getMangling', CXString, CXCursor)
    api.specialized = fn('clang_getSpecializedCursorTemplate', CXCursor, CXCursor)
    api.isNull = fn('clang_Cursor_isNull', c_int, CXCursor)
    api.definition = fn('clang_getCursorDefinition', CXCursor, CXCursor)
    api.inclusions = fn('clang_getInclusions', None, c_void_p, INCLUSION, c_void_p)
    api.fileName = fn('clang_getFileName', CXString, c_void_p)
    # A type's text with every name qualified: LLVM 21 and later (too_old).
    api.fullyQualified = fn('clang_getFullyQualifiedName', CXString, CXType, c_void_p, c_uint)
    api.printingPolicy = fn('clang_getCursorPrintingPolicy', c_void_p, CXCursor)
    api.pointeeType = fn('clang_getPointeeType', CXType, CXType)
    api.elementType = fn('clang_getArrayElementType', CXType, CXType)
    api.classType = fn('clang_Type_getClassType', CXType, CXType)
    api.numArgTypes = fn('clang_getNumArgTypes', c_int, CXType)
    api.namedType = fn('clang_Type_getNamedType', CXType, CXType)
    api.modifiedType = fn('clang_Type_getModifiedType', CXType, CXType)
    api.unqualified = fn('clang_getUnqualifiedType', CXType, CXType)
    api.isVirtual = fn('clang_CXXMethod_isVirtual', c_uint, CXCursor)
    api.isPure = fn('clang_CXXMethod_isPureVirtual', c_uint, CXCursor)
    api.overridden = fn('clang_getOverriddenCursors', None, CXCursor, POINTER(POINTER(CXCursor)), POINTER(c_uint))
    api.disposeOverridden = fn('clang_disposeOverriddenCursors', None, POINTER(CXCursor))
    api.referenced = fn('clang_getCursorReferenced', CXCursor, CXCursor)
    api.hashCursor = fn('clang_hashCursor', c_uint, CXCursor)
    api.equalCursors = fn('clang_equalCursors', c_uint, CXCursor, CXCursor)
    api.fileContents = fn('clang_getFileContents', c_void_p, c_void_p, c_void_p, POINTER(ctypes.c_size_t))
    api.varInitializer = fn('clang_Cursor_getVarDeclInitializer', CXCursor, CXCursor)
    api.storageClass = fn('clang_Cursor_getStorageClass', c_int, CXCursor)
    api.tlsKind = fn('clang_getCursorTLSKind', c_int, CXCursor)
    api.canonicalType = fn('clang_getCanonicalType', CXType, CXType)
    api.isConstType = fn('clang_isConstQualifiedType', c_uint, CXType)
    api.sizeOf = fn('clang_Type_getSizeOf', ctypes.c_longlong, CXType)
    api.usr = fn('clang_getCursorUSR', CXString, CXCursor)
    api.access = fn('clang_getCXXAccessSpecifier', c_int, CXCursor)
    api.isPOD = fn('clang_isPODType', c_uint, CXType)
    api.evaluate = fn('clang_Cursor_Evaluate', c_void_p, CXCursor)
    api.evalKind = fn('clang_EvalResult_getKind', c_int, c_void_p)
    api.evalDouble = fn('clang_EvalResult_getAsDouble', ctypes.c_double, c_void_p)
    api.evalLongLong = fn('clang_EvalResult_getAsLongLong', ctypes.c_longlong, c_void_p)
    api.evalIsUnsigned = fn('clang_EvalResult_isUnsignedInt', c_uint, c_void_p)
    api.evalUnsigned = fn('clang_EvalResult_getAsUnsigned', ctypes.c_ulonglong, c_void_p)
    api.evalDispose = fn('clang_EvalResult_dispose', None, c_void_p)
    api.canonicalCursor = fn('clang_getCanonicalCursor', CXCursor, CXCursor)
    api.templateArgCount = fn('clang_Cursor_getNumTemplateArguments', c_int, CXCursor)
    api.templateArgType = fn('clang_Cursor_getTemplateArgumentType', CXType, CXCursor, c_uint)
    # The needs pass (M2): which operator an expression is (LLVM 17 and later).
    api.binaryKind = fn('clang_getCursorBinaryOperatorKind', c_int, CXCursor)
    api.unaryKind = fn('clang_getCursorUnaryOperatorKind', c_int, CXCursor)
    return api


def find_libclang(named, compiler):
    if named:
        return named
    folder = pathlib.Path(compiler).resolve().parent
    for candidate in (folder / 'libclang.dll', folder.parent / 'lib' / 'libclang.so', folder.parent / 'lib' / 'libclang.dylib',
                      folder.parent / 'lib64' / 'libclang.so'):
        if candidate.exists():
            return str(candidate)
    for candidate in sorted(folder.parent.glob('lib*/libclang.so*')):
        return str(candidate)
    sys.exit(f'instrument.py: libclang was not found beside {compiler}; name it with --libclang')


def own_resource_dir(libclang, compiler):
    """libclang takes its built-in headers (stdarg.h and the like) from beside the compiler the command names. A libclang
    that is not that compiler's own (a cross build: Android's NDK has none) is given its own folder, or it looks for
    its version's headers in the compiler's tree (seen: the NDK's lib/clang/22 for LLVM 22's libclang). Both the folder
    the library is named in and the one it is are searched: a distribution's LLVM tree links its libclang from the
    system's library folder (Ubuntu: /usr/lib/llvm-18/lib/libclang.so.1 is /usr/lib/x86_64-linux-gnu/libclang-18.so.18,
    the headers in /usr/lib/llvm-18/lib/clang/18)."""
    named = pathlib.Path(libclang).absolute()
    own = named.resolve().parent
    if own == pathlib.Path(compiler).resolve().parent:
        return None
    bases = dict.fromkeys(base for folder in (named.parent, own) for base in (folder.parent / 'lib' / 'clang', folder / 'clang'))
    candidates = sorted((d for base in bases if base.is_dir() for d in base.iterdir() if (d / 'include' / 'stdarg.h').exists()),
                        key=lambda d: [int(x) for x in d.name.split('.') if x.isdigit()])
    if not candidates:
        sys.exit(f'instrument.py: no built-in headers (lib/clang/<version>/include) beside {libclang}')
    return str(candidates[-1])


class Unit:
    def __init__(self, api, tu, source, root):
        self.api, self.tu = api, tu
        self.source = pathlib.Path(source)
        self.text = self.source.read_bytes()
        try:
            self.label = self.source.resolve().relative_to(pathlib.Path(root).resolve()).as_posix()
        except ValueError:
            self.label = self.source.name
        self.edits = []
        self.rows = []
        self.facts = []  # per row, in order: (cursor, name, signature, kind)
        self.functions = []
        self.text_calls = []  # N-4002: each function a text parameter is handed to (TextUses.call), as called
        self.text_helpers = []  # N-4002: OUTPUT.texts
        self.text_types = None  # N-4002: the types reader text_identity names a template instance's record with
        self.marks = {}
        self.left = []
        self.defines = set()
        self.main_file = None
        self.types_head = b''   # before the source: what the type rows need
        self.types_tail = b''   # after it: the rows
        self.types_part = {}
        # 1.5: the unit's numbers (numbers_of), each one's uses, the reasons numbers were not named, the constants
        self.numbers = []
        self.number_index = {}
        self.number_uses = []
        self.number_skips = {}
        self.constants = {}
        self.unused_marked = set()
        self.replaces = []
        # 1.5's tables: the candidates (table_candidate), the variables a file-scope initializer reads (a table read
        # there stays as it is: made writable, its reader would be initialized at run time), the rows, the reasons
        self.table_candidates = []
        # Places (the cook reads them): the placement argument reads and helper calls of each function with a row, and
        # the object factory's rows when this unit is NameObjFactory.cpp (OUTPUT.places)
        self.places_part = {'functions': [], 'factory': None}
        self.init_reads = set()
        self.tables = []
        self.table_skips = {}
        self.constexpr_rows = 0  # varargs.md section 4: luma_cx_<n>, one per constexpr function's call row

    def string(self, cx):
        raw = self.api.cstring(cx)
        text = raw.decode('utf-8', 'replace') if raw else ''
        self.api.dispose(cx)
        return text

    def children(self, cursor):
        found = []

        def visit(child, _parent, _data):
            found.append(CXCursor.from_buffer_copy(child))
            return 1  # continue: this cursor's children are asked for by the caller

        self.api.visit(cursor, VISITOR(visit), None)
        return found

    def offset(self, location):
        """A location's place in the main file, or None when it is elsewhere or inside a macro's expansion."""
        if not self.api.inMain(location):
            return None
        file, line, column, expanded, spelled = c_void_p(), c_uint(), c_uint(), c_uint(), c_uint()
        self.api.expansion(location, byref(file), byref(line), byref(column), byref(expanded))
        self.api.spellingLocation(location, byref(file), byref(line), byref(column), byref(spelled))
        return expanded.value if expanded.value == spelled.value else None

    def expansion_offset(self, location):
        """A location's place in the main file where it is written, a macro's name for a place inside its expansion; None
        when it is elsewhere."""
        file, line, column, expanded = c_void_p(), c_uint(), c_uint(), c_uint()
        self.api.expansion(location, byref(file), byref(line), byref(column), byref(expanded))
        if not file.value:
            return None
        if self.main_file is None:
            self.main_file = os.path.normcase(os.path.abspath(self.source))
        if os.path.normcase(os.path.abspath(self.string(self.api.fileName(file)))) != self.main_file:
            return None
        return expanded.value

    def line(self, cursor):
        file, line, column, offset = c_void_p(), c_uint(), c_uint(), c_uint()
        self.api.expansion(self.api.location(cursor), byref(file), byref(line), byref(column), byref(offset))
        return line.value

    def in_main(self, cursor):
        return bool(self.api.inMain(self.api.location(cursor)))

    def expanded_in_main(self, cursor):
        """Written in the main file, or made there by a macro whose use is in it (NEW_NERVE's sInstance)."""
        file, line, column, offset = c_void_p(), c_uint(), c_uint(), c_uint()
        self.api.expansion(self.api.location(cursor), byref(file), byref(line), byref(column), byref(offset))
        if not file.value:
            return False
        if self.main_file is None:
            self.main_file = os.path.normcase(os.path.abspath(self.source))
        return os.path.normcase(os.path.abspath(self.string(self.api.fileName(file)))) == self.main_file

    def defined_here(self, cursor):
        definition = self.api.definition(cursor)
        return not self.api.isNull(definition) and self.in_main(definition)

    def scope(self, cursor):
        """The names around a declaration, outermost first: (name, kind, cursor). None when one has no name to call
        it by or is a template."""
        parts = []
        parent = self.api.semanticParent(cursor)
        while parent.kind != K_TRANSLATION_UNIT and not self.api.isNull(parent):
            if parent.kind in (K_CLASS_TEMPLATE, K_CLASS_PARTIAL, K_FUNCTION_TEMPLATE) or parent.kind in FUNCTIONS:
                return None
            name = self.string(self.api.spelling(parent))
            if parent.kind == K_NAMESPACE:
                parts.append((name, K_NAMESPACE, parent))  # '' for an unnamed namespace
            elif parent.kind in (K_STRUCT, K_UNION, K_CLASS):
                if not name or not self.api.isNull(self.api.specialized(parent)):
                    return None
                parts.append((name, K_CLASS, parent))
            elif parent.kind not in (K_LINKAGE, K_UNEXPOSED_DECL):
                return None
            parent = self.api.semanticParent(parent)
        parts.reverse()
        return parts

    def walk(self, cursor):
        for child in self.children(cursor):
            if child.kind in FUNCTIONS:
                if self.api.isDefinition(child) and self.in_main(child):
                    left = len(self.left)
                    self.function(child)
                    if len(self.left) != left:
                        self.count_numbers(child, 'its function has no row (' + self.left[-1].split('\t')[-1] + ')')
            elif child.kind in (K_FUNCTION_TEMPLATE, K_CLASS_TEMPLATE, K_CLASS_PARTIAL) and self.in_main(child):
                self.count_numbers(child, 'in a template')
            elif child.kind == K_VAR:
                if self.api.isDefinition(child) and self.api.linkage(child) == LINKAGE_EXTERNAL and self.expanded_in_main(child):
                    self.defines.add(self.string(self.api.mangling(child)))
                if self.api.isDefinition(child) and self.in_main(child):
                    self.table_candidate(child)
            elif child.kind in SCOPES and (self.in_main(child) or self.expanded_in_main(child)):
                # A scope a macro opens in this file (`extern "C"` in one) holds this file's functions too.
                self.walk(child)

    # varargs.md section 1: what may have no row. Any other reason stops the build, naming the function.
    LEFT_OUT_REASONS = ('in a template or an unnamed class', 'a template specialization', 'an allocation function')

    def leave(self, name, line, why):
        if why not in self.LEFT_OUT_REASONS:
            sys.exit(f'instrument.py: {self.label}:{line}: {name} would have no row ({why}); every function but a '
                     "template's and an allocation function has one (docs/modding/reference/lumascript/compiled-form.md)")
        self.left.append(f'{name}\t{line}\t{why}')

    def type_text(self, cxtype):
        """A type as the rows write it (language/types.md): every record, enum and alias by its qualified name,
        the one its own row has (`Mario::MovementStates &`, not `MovementStates &`), so no reader repeats C++'s lookup;
        an alias stays an alias (`u32`, `uint32_t`). None for a type no mod can write."""
        policy = self.__dict__.get('policy')
        if policy is None:
            policy = self.policy = self.api.printingPolicy(self.api.cursor(self.tu))
        text = self.string(self.api.fullyQualified(cxtype, policy, 0))
        # clang qualifies through pointers, references and pointers to members, but leaves an array's element and a
        # function type's result and parameters as written: each named part there is put in its qualified form, the
        # longest first, where it stands as a whole name (not after `::`, which is already a qualified one's tail).
        named = {}
        self.named_parts(cxtype, named, policy)
        for written in sorted(named, key=len, reverse=True):
            if named[written] != written:
                qualified = named[written]
                text = re.sub(r'(?<![\w:])' + re.escape(written) + r'(?![\w])', lambda _: qualified, text)
        text = text.replace('(anonymous namespace)::', '')
        # varargs.md section 2: a va_list, whole, is `va_list` on every platform, whatever the compiler's type is (a
        # char*, a one-element array that a parameter decays to a pointer to, a struct); any other use of it is not
        # a type a mod writes.
        if re.fullmatch(r'(std::)?va_list|__builtin_va_list|(struct )?__va_list_tag \*|std::__va_list', text):
            return 'va_list'
        return None if re.search(r'\(unnamed|\(anonymous|\(lambda|type-parameter-|decltype\(|__va_list|\bva_list\b', text) else text

    def named_parts(self, t, named, policy):
        """The named types a type is made of (records, enums, typedefs; not inside template arguments, which a name's
        qualified form holds): written spelling -> qualified spelling."""
        api = self.api
        k = t.kind
        if k in (T_ELABORATED,):
            # LLVM 21 and older wrap a name as written (`Operation` in a member of CustomTagProcessor) in an elaborated
            # type, whose named type spells it qualified: the written spelling is this one's (GH/110).
            u = api.unqualified(t)
            named.setdefault(self.string(api.typeSpelling(u)), self.string(api.fullyQualified(u, policy, 0)))
            self.named_parts(api.namedType(t), named, policy)
        elif k == T_ATTRIBUTED:
            self.named_parts(api.modifiedType(t), named, policy)
        elif k in (T_POINTER, T_BLOCK_POINTER, T_LVALUE, T_RVALUE):
            self.named_parts(api.pointeeType(t), named, policy)
        elif k in (T_CONSTANT_ARRAY, T_INCOMPLETE_ARRAY, T_VARIABLE_ARRAY, T_DEPENDENT_ARRAY):
            self.named_parts(api.elementType(t), named, policy)
        elif k == T_MEMBER_POINTER:
            self.named_parts(api.pointeeType(t), named, policy)
            self.named_parts(api.classType(t), named, policy)
        elif k in (T_FUNCTION_NO_PROTO, T_FUNCTION_PROTO):
            self.named_parts(api.resultType(t), named, policy)
            for i in range(max(api.numArgTypes(t), 0)):
                self.named_parts(api.argType(t, i), named, policy)
        elif k in (T_UNEXPOSED, T_RECORD, T_ENUM, T_TYPEDEF):
            u = api.unqualified(t)
            named.setdefault(self.string(api.typeSpelling(u)), self.string(api.fullyQualified(u, policy, 0)))

    def function(self, cursor):
        api = self.api
        spelling = self.string(api.spelling(cursor))
        line = self.line(cursor)
        scope = self.scope(cursor)
        if scope is None:
            return self.leave(spelling, line, 'in a template or an unnamed class')
        qualified = '::'.join([name for name, _, _ in scope if name] + [spelling])
        if not api.isNull(api.specialized(cursor)):
            return self.leave(qualified, line, 'a template specialization')
        if spelling.startswith('operator new') or spelling.startswith('operator delete'):
            return self.leave(qualified, line, 'an allocation function')
        body = [c for c in self.children(cursor) if c.kind == K_COMPOUND]
        if len(body) != 1:
            return self.leave(qualified, line, 'no plain body')
        at = self.offset(api.rangeStart(api.extent(body[0])))
        # varargs.md: a head that begins with a macro (NEBULA_GAME_API) is read from where the macro is written.
        start = self.expansion_offset(api.rangeStart(api.extent(cursor)))
        if at is None or start is None or start > at or self.text[at:at + 1] != b'{':
            return self.leave(qualified, line, 'written by a macro')
        head = self.text[start:at].decode('utf-8', 'replace')
        if re.search(r'\b(consteval|noreturn|naked)\b', head):
            sys.exit(f'instrument.py: {self.label}:{line}: {qualified} is consteval, noreturn or naked: no row is made for '
                     'it, and every function has one (docs/modding/reference/lumascript/compiled-form.md)')
        constexpr = bool(re.search(r'\bconstexpr\b', head))
        fntype = api.type(cursor)
        variadic = bool(api.variadic(fntype))
        if constexpr and (variadic or cursor.kind in (K_CONSTRUCTOR, K_DESTRUCTOR)):
            sys.exit(f'instrument.py: {self.label}:{line}: {qualified} is a constexpr constructor, destructor or variadic '
                     'function: a call row cannot call it (docs/modding/reference/lumascript/compiled-form.md)')
        if variadic and not self.calls_va_list(body[0]):
            # varargs.md section 3: a variadic function's work is done by a va_list sibling, which has the full row.
            sys.exit(f'instrument.py: {self.label}:{line}: {qualified} takes a variable number of arguments and calls no '
                     'function with a va_list parameter or `...`: move its work into a va_list sibling (varargs.md section 3)')

        # The class the function belongs to, as the function's own code names it.
        owner = None
        if scope and scope[-1][1] == K_CLASS and cursor.kind != K_FUNCTION:
            owner = '::'.join(name for name, _, _ in scope if name)
            if all(name for name, _, _ in scope):
                owner = '::' + owner
        local = api.linkage(cursor) == LINKAGE_INTERNAL or any(kind == K_CLASS and self.defined_here(c) for _, kind, c in scope)
        if local and self.label is None:
            return None  # gen_types' header pass: a unit's own function is named by its file, which that pass has not
        name = f'{self.label}#{qualified}' if local else qualified

        edits = []
        params = []
        for i in range(api.numArgs(cursor)):
            parameter = api.argument(cursor, i)
            text = self.type_text(api.argType(fntype, i))
            if text is None:
                return self.leave(qualified, line, f'parameter {i + 1} has a type with no name')
            identifier = self.string(api.spelling(parameter))
            if not identifier:
                end = self.offset(api.rangeEnd(api.extent(parameter)))
                begin = self.offset(api.rangeStart(api.extent(parameter)))
                written = self.text[begin:end] if begin is not None and end is not None else b'('
                if any(c in written for c in b'([=') or not written.strip():
                    return self.leave(qualified, line, f'parameter {i + 1} has no name and cannot be given one')
                identifier = f'luma_p{i + 1}'
                edits.append((end, f' {identifier}'.encode()))
            params.append((text, identifier))

        signature_args = ', '.join(text for text, _ in params)
        pointers = ', '.join(f'(void*)&{identifier}' for _, identifier in params)
        if variadic:
            # varargs.md section 3: before hooks only, told with the fixed parameters and a va_list of the rest.
            if not params:
                sys.exit(f'instrument.py: {self.label}:{line}: {qualified} takes only `...`: no parameter to start a '
                         'va_list from')
            signature_args = f'{signature_args}, ...'
            if cursor.kind in (K_CONSTRUCTOR, K_DESTRUCTOR):
                signature = f'({signature_args})'
                first = '(void*)this'
            else:
                result = self.type_text(api.resultType(fntype))
                if result is None:
                    return self.leave(qualified, line, 'its result has a type with no name')
                member = owner is not None and not api.isStatic(cursor)
                const = member and bool(api.isConst(cursor))
                signature = f'{result}({signature_args})' + (' const' if const else '')
                first = 'const_cast<void*>(static_cast<const void*>(this))' if member else 'nullptr'
            macro = f'LUMA_TELL_VA({quote(name)}, {quote(signature)}, {params[-1][1]}, ({first}, {pointers}))'
            kind = 'tell'
        elif cursor.kind in (K_CONSTRUCTOR, K_DESTRUCTOR):
            signature = f'({signature_args})'
            first = '(void*)this'
            macro = f'LUMA_TELL({quote(name)}, {quote(signature)}, ({first}{", " + pointers if pointers else ""}))'
            kind = 'tell'
        else:
            result = self.type_text(api.resultType(fntype))
            if result is None:
                return self.leave(qualified, line, 'its result has a type with no name')
            member = owner is not None and not api.isStatic(cursor)
            const = member and bool(api.isConst(cursor))
            signature = f'{result}({signature_args})' + (' const' if const else '')
            passed = ', '.join(f'::luma::arg<{text}>(luma_a[{i + 1}])' for i, (text, _) in enumerate(params))
            taken = [f'::luma::Param<{text}> {identifier}' for text, identifier in params]
            given = [f'static_cast<::luma::Param<{text}>&&>({identifier})' for text, identifier in params]
            if member:
                self_type = f'const {owner}' if const else owner
                call = f'static_cast<{self_type}*>(luma_a[0])->{owner}::{spelling}({passed})'
                taken.insert(0, f'{self_type}* luma_self')
                given.insert(0, 'this')
                first = 'const_cast<void*>(static_cast<const void*>(luma_self))'
            else:
                call = f'{owner + "::" if owner else qualified_call(scope)}{spelling}({passed})'
                first = 'nullptr'
            alias = ''
            if ',' in result:
                alias, result = f'typedef {result} luma_result; ', 'luma_result'
            macro = (f'{alias}LUMA_HOOK({quote(name)}, {quote(signature)}, {result}, {call}, ({", ".join(taken)}), '
                     f'({", ".join(given)}), ({first}{", " + pointers if pointers else ""}))')
            kind = 'hook'
            if constexpr:
                # varargs.md section 4: the row after the function's end, at the scope it is defined in; nothing in its
                # body (a constexpr function holds no static, and its numbers stay written: the compiler may evaluate it).
                end = self.offset(api.rangeEnd(api.extent(cursor)))
                if end is None or alias or member:
                    sys.exit(f'instrument.py: {self.label}:{line}: {qualified}: a constexpr method, one whose result type '
                             'holds a comma, or one whose end a macro writes has no call row (varargs.md section 4)')
                if self.identity(cursor) != (name, signature):
                    sys.exit(f'instrument.py: {self.label}:{line}: the row {name} {signature} is named '
                             f'{self.identity(cursor)} by identity()')
                self.constexpr_rows += 1
                row = f'LUMA_CALL_ROW(luma_cx_{self.constexpr_rows}, {quote(name)}, {quote(signature)}, {result}, {call});'
                self.edits += edits + [(end, f'\n{row}\n'.encode())]
                self.rows.append(f'{name}\t{signature}\tcall\t{line}')
                self.facts.append((cursor, name, signature, 'free'))
                self.count_numbers(cursor, 'a constexpr function (the compiler may evaluate it)')
                return
        edits.append((at + 1, f' {macro}'.encode()))
        if self.identity(cursor) != (name, signature):
            # The name and signature an override is given (identity) are the row's own, by one rule: checked on every row.
            sys.exit(f'instrument.py: {self.label}:{line}: the row {name} {signature} is named {self.identity(cursor)} '
                     'by identity()')
        self.edits += edits
        self.rows.append(f'{name}\t{signature}\t{kind}\t{line}')
        role = {K_CONSTRUCTOR: 'constructor', K_DESTRUCTOR: 'destructor'}.get(cursor.kind)
        if role is None:
            role = 'free' if owner is None else 'static' if api.isStatic(cursor) else 'method'
        self.facts.append((cursor, name, signature, role))
        self.numbers_of(cursor, name, signature)

    # 1.5: game data in code by name. Each number written in a row's code (and each use there of a file's number
    # constant) is read from one unit-local record, luma_numbers, which the copy defines before the source with the
    # numbers as written: so the build is the source's, number for number, and a mod changes one by its name.
    def calls_va_list(self, body):
        # True when the body calls a function with a va_list parameter, or another variadic one (varargs.md section 3).
        api = self.api
        found = []

        def visit(child, _parent, _data):
            c = CXCursor.from_buffer_copy(child)
            if c.kind == K_CALL_EXPR:
                target = api.referenced(c)
                if not api.isNull(target) and target.kind in FUNCTIONS:
                    t = api.type(target)
                    if api.variadic(t) or any(self.type_text(api.argType(t, i)) == 'va_list'
                                              for i in range(max(api.numArgTypes(t), 0))):
                        found.append(True)
                        return 0  # break
            return 2  # recurse

        api.visit(body, VISITOR(visit), None)
        return bool(found)

    def numbers_of(self, cursor, name, signature):
        """Names the numbers of one row's code (its member initializers and body): `name.k`, k from 1 in source order."""
        if self.label.startswith('Game/System/Luma'):
            # The kernel's own numbers (its tables' sizes, its hashes' constants) are not the game's data.
            return self.count_numbers(cursor, "the kernel's own code")
        found = []
        # A constructor's base written as a template (`: InlineVector< T, 4 >()`): its arguments are its children here.
        for child in self.without_template_arguments(self.children(cursor)):
            if child.kind in (K_PARM, K_TYPE_REF, K_TEMPLATE_REF, K_NAMESPACE_REF, K_MEMBER_REF) or 400 <= child.kind < 500:
                continue
            if cursor.kind != K_CONSTRUCTOR and child.kind != K_COMPOUND:
                # Beside the body, a function has only its type (an array size: `f32 (*f())[4]`); a constructor's
                # member initializers are code outside its body.
                self.count_numbers(child, "a function's type")
                continue
            self.find_numbers(child, [cursor], found)
        place = 0
        for start, end, ctype, kind, written, line, constant in found:
            if constant is None:
                place += 1
                number = (name, signature, place)
            else:
                number = self.constants[constant][:3]
            self.number_uses.append((start, end, number))
            if number not in self.number_index:
                self.number_index[number] = len(self.numbers)
                self.numbers.append({'name': number[0], 'signature': number[1], 'place': number[2], 'type': ctype,
                                     'kind': kind, 'value': written, 'line': line})

    def skip_number(self, why, cursor=None):
        self.number_skips[why] = self.number_skips.get(why, 0) + 1

    def count_numbers(self, cursor, why):
        """The numbers of a tree that are not named (the cursor itself too): counted, with the reason, for the
        completeness report."""
        if cursor.kind in (K_INTEGER_LITERAL, K_FLOATING_LITERAL):
            if self.offset(self.api.rangeStart(self.api.extent(cursor))) is not None:
                self.skip_number(why)
            return
        for child in self.children(cursor):
            if child.kind in (K_INTEGER_LITERAL, K_FLOATING_LITERAL):
                if self.offset(self.api.rangeStart(self.api.extent(child))) is not None:
                    self.skip_number(why)
            else:
                self.count_numbers(child, why)

    def find_numbers(self, cursor, parents, found):
        """Every number of an expression tree that may be read at run time, into found (start, end, C type, kind,
        written, line, constant): constant is None for a number written here, or the constant's key for a use of a
        file's number constant. What the language needs as a constant, and what is not a tuning number, is counted
        in number_skips with its reason."""
        api = self.api
        k = cursor.kind
        if k in (K_INTEGER_LITERAL, K_FLOATING_LITERAL):
            return self.literal(cursor, parents, found)
        if k == K_DECL_REF_EXPR:
            # A function's template arguments are its children: what the language needs as a constant.
            self.constant_use(cursor, parents, found)
            return self.count_numbers(cursor, 'a template argument')
        if k in (K_TYPE_REF, K_TEMPLATE_REF, K_NAMESPACE_REF, K_MEMBER_REF, K_OVERLOADED_REF, K_VARIABLE_REF,
                 K_STATIC_ASSERT) or 400 <= k < 500:
            return self.count_numbers(cursor, 'a constant the language needs (a type, a template argument, an assert)')
        if k == K_UNARY_EXPR:
            return self.count_numbers(cursor, 'inside sizeof or alignof')
        if k in (K_ASM, K_MS_ASM):
            return self.count_numbers(cursor, 'inside assembly')
        children = self.children(cursor)
        children = self.without_template_arguments(children)
        if k in K_CASTS and len(children) > 1:
            for child in children[:-1]:
                self.count_numbers(child, "a cast's type (an array size)")
            children = children[-1:]
        elif k == K_NEW:
            kept = []
            for child in children:
                if self.literal_cursor(child) is not None:
                    self.count_numbers(child, "an array size in new")
                else:
                    kept.append(child)
            children = kept
        if k == K_CASE:
            for child in children[:-1]:
                self.count_numbers(child, 'a case label')
            children = children[-1:]
        elif k == K_VAR:
            initializer = api.varInitializer(cursor)
            head = self.head_text(cursor)
            vtype = api.canonicalType(api.type(cursor))
            if api.storageClass(cursor) == SC_STATIC or api.tlsKind(cursor) != 0:
                # A table it reads stays as it is too: made writable, the static's start would be a guarded one.
                if not api.isNull(initializer):
                    self.reads_in(initializer)
                return self.count_numbers(cursor, "a local static's initializer (lifting it would make the static's start a guarded one)")
            if re.search(r'\bconstexpr\b', head):
                return self.count_numbers(cursor, 'a constexpr')
            if api.isConstType(vtype) and vtype.kind in T_WHOLE + (T_ENUM,):
                return self.count_numbers(cursor, 'a const whole number (the language may use it as a constant)')
            kept = []
            for child in children:
                if not api.isNull(initializer) and api.equalCursors(child, initializer):
                    kept.append(child)
                else:
                    self.count_numbers(child, 'an array size or a type of a local')
            children = kept
        elif k in (K_STRUCT, K_UNION, K_CLASS, K_ENUM_DECL, K_TYPEDEF, K_TYPE_ALIAS, K_FIELD, K_USING_DECL,
                   K_USING_DIRECTIVE, K_NAMESPACE_ALIAS, K_FUNCTION, K_METHOD, K_CLASS_TEMPLATE, K_FUNCTION_TEMPLATE):
            return self.count_numbers(cursor, 'a declaration inside a function (a local type)')
        elif k == K_IF and re.match(rb'if\s+constexpr\b', self.text_of(cursor) or b''):
            self.count_numbers(children[0], 'an if constexpr condition')
            children = children[1:]
        elif k == K_ARRAY_SUBSCRIPT and len(children) == 2:
            self.whole_only(children[1], parents + [cursor], found, 'an index')
            children = children[:1]
        elif k in (K_BINARY, K_COMPOUND_ASSIGN) and len(children) == 2:
            op = self.operator_between(children[0], children[1])
            if op in (b'<<', b'>>', b'&', b'|', b'^', b'<<=', b'>>=', b'&=', b'|=', b'^='):
                for child in children:
                    self.whole_only(child, parents + [cursor], found, 'a bit pattern or a shift count')
                return
        elif k == K_UNARY_OPERATOR and len(children) == 1:
            text = self.text_of(cursor) or b''
            if text.startswith(b'~'):
                return self.whole_only(children[0], parents + [cursor], found, 'a bit pattern or a shift count')
            if text.startswith(b'&'):
                # The address of a file's constant stays the constant's own.
                return self.find_numbers_no_constants(children[0], parents + [cursor], found)
        for child in children:
            self.find_numbers(child, parents + [cursor], found)

    def without_template_arguments(self, children):
        """The children less those written inside a template's argument list (`InlineVector< T, 4 >()`: the 4 is a
        child of the expression, after its TemplateRef), each such one counted."""
        refs = [c for c in children if c.kind == K_TEMPLATE_REF]
        if not refs:
            return children
        spans = []
        for ref in refs:
            end = self.offset(self.api.rangeEnd(self.api.extent(ref)))
            if end is None:
                continue
            at = end
            while at < len(self.text) and self.text[at:at + 1] in b' \t\r\n':
                at += 1
            if self.text[at:at + 1] != b'<':
                continue
            depth = 0
            close = None
            for i in range(at, min(len(self.text), at + 4096)):
                c = self.text[i:i + 1]
                if c == b'<':
                    depth += 1
                elif c == b'>':
                    depth -= 1
                    if depth == 0:
                        close = i
                        break
            if close is not None:
                spans.append((at, close))
        kept = []
        for child in children:
            start = self.offset(self.api.rangeStart(self.api.extent(child)))
            if start is not None and any(a < start < b for a, b in spans):
                self.count_numbers(child, 'a template argument')
            else:
                kept.append(child)
        return kept

    def find_numbers_no_constants(self, cursor, parents, found):
        if cursor.kind == K_DECL_REF_EXPR:
            return self.count_numbers(cursor, 'a template argument')
        if cursor.kind in (K_UNEXPOSED_EXPR, K_PAREN):
            for child in self.children(cursor):
                self.find_numbers_no_constants(child, parents + [cursor], found)
            return
        self.find_numbers(cursor, parents, found)

    def whole_only(self, cursor, parents, found, why):
        """An operand where a whole number is not a tuning number (through implicit conversions and parentheses)."""
        if cursor.kind == K_INTEGER_LITERAL:
            return self.skip_number(why) if self.offset(self.api.rangeStart(self.api.extent(cursor))) is not None else None
        if cursor.kind in (K_UNEXPOSED_EXPR, K_PAREN):
            for child in self.children(cursor):
                self.whole_only(child, parents + [cursor], found, why)
            return
        self.find_numbers(cursor, parents, found)

    def text_of(self, cursor):
        start = self.offset(self.api.rangeStart(self.api.extent(cursor)))
        end = self.offset(self.api.rangeEnd(self.api.extent(cursor)))
        return None if start is None or end is None else self.text[start:end]

    def head_text(self, cursor):
        """A declaration's text up to its name."""
        start = self.offset(self.api.rangeStart(self.api.extent(cursor)))
        at = self.offset(self.api.location(cursor))
        return '' if start is None or at is None else self.text[start:at].decode('utf-8', 'replace')

    def operator_between(self, a, b):
        end = self.offset(self.api.rangeEnd(self.api.extent(a)))
        start = self.offset(self.api.rangeStart(self.api.extent(b)))
        if end is None or start is None or start < end:
            return None
        return COMMENT.sub(b'', self.text[end:start]).strip()

    def number_type(self, cursor, parents):
        """The type the program reads the number as: the implicit conversion's around it when that is a number type
        (so a list initializer does not narrow, and an overload is chosen as before), else the number's own."""
        api = self.api
        for parent in reversed(parents):
            if parent.kind == K_UNEXPOSED_EXPR:
                t = api.canonicalType(api.type(parent))
                if t.kind in T_NUMBER_KINDS:
                    return t
                continue
            if parent.kind == K_PAREN:
                continue
            break
        return api.canonicalType(api.type(cursor))

    def literal(self, cursor, parents, found):
        api = self.api
        start = self.offset(api.rangeStart(api.extent(cursor)))
        end = self.offset(api.rangeEnd(api.extent(cursor)))
        if start is None or end is None:
            return self.skip_number('written inside a macro')
        written = self.text[start:end].decode('ascii', 'replace')
        value = number_value(written, cursor.kind == K_FLOATING_LITERAL)
        if value is None:
            return self.skip_number('a number form instrument.py does not read')
        # A minus written before the number is part of it: "-2.0f" is one number.
        outer = list(parents)
        if outer and outer[-1].kind == K_UNARY_OPERATOR and (self.text_of(outer[-1]) or b'').startswith(b'-') and \
                self.offset(api.rangeEnd(api.extent(outer[-1]))) == end:
            start = self.offset(api.rangeStart(api.extent(outer[-1])))
            written = self.text[start:end].decode('ascii', 'replace')
            value = -value
            outer = outer[:-1]
        if value in (0, 1, -1):
            return self.skip_number('0, 1 or -1 (an identity, not a tuning number)')
        t = self.number_type(cursor, outer)
        kind = number_kind(t.kind, api.sizeOf(t))
        if kind is None:
            t = api.canonicalType(api.type(cursor))
            kind = number_kind(t.kind, api.sizeOf(t))
        if kind is None:
            return self.skip_number('a number of a type a mod does not write (long double, 128 bits)')
        ctype = self.string(api.typeSpelling(t))
        found.append((start, end, ctype, kind, written, self.line(cursor), None))

    def constant_use(self, cursor, parents, found):
        """A use of a file's number constant (`const f32 cWalkSpeed = 2.0f;` at namespace scope or a class's static)
        is read from the constant's one entry, named by the constant."""
        api = self.api
        target = api.referenced(cursor)
        if api.isNull(target) or target.kind != K_VAR:
            return
        key = self.constant_key(target)
        if key is None:
            return
        start = self.offset(api.rangeStart(api.extent(cursor)))
        end = self.offset(api.rangeEnd(api.extent(cursor)))
        if start is None or end is None:
            return self.skip_number("a file's constant used inside a macro")
        entry = self.constants[key]
        found.append((start, end, entry[3], entry[4], entry[5], self.line(cursor), key))

    def constant_key(self, var):
        """The entry of a file's number constant, made at its first use: (name, '', 0) plus its type, kind and
        initializer; None when it is not one (defined in another file, not const, constexpr, not a number written
        out, or private to a class)."""
        api = self.api
        usr = self.string(api.usr(var))
        if usr in self.constants:
            return usr if self.constants[usr] is not None else None
        self.constants[usr] = None
        definition = api.definition(var)
        if api.isNull(definition) or not self.in_main(definition):
            return None
        vtype = api.canonicalType(api.type(definition))
        parent = api.semanticParent(definition)
        if parent.kind in FUNCTIONS or not api.isConstType(vtype) or re.search(r'\bconstexpr\b', self.head_text(definition)):
            return None
        if parent.kind in (K_STRUCT, K_UNION, K_CLASS) and api.access(definition) in (2, 3):
            return None
        # A file's bool constant is a switch a mod may set (kind 11, 0 or 1); a bool written in code is no number.
        kind = 11 if vtype.kind == T_BOOL and api.sizeOf(vtype) == 1 else number_kind(vtype.kind, api.sizeOf(vtype))
        initializer = api.varInitializer(definition)
        if kind is None or api.isNull(initializer):
            return None
        literal = self.literal_cursor(initializer)
        text = (self.text_of(initializer) or b'').decode('ascii', 'replace').strip()
        if literal is None or not text:
            # An expression (`1.0f / 60.0f`, `cOther * 2`): the compiler's own value of it, written so that it reads
            # back to the same bits as the constant's type.
            text = self.evaluated(initializer, kind)
            if text is None:
                self.skip_number("a file's constant whose value the compiler does not give (not a constant expression)")
                return None
        scope = self.scope(definition)
        if scope is None:
            return None
        qualified = '::'.join([n for n, _, _ in scope if n] + [self.string(api.spelling(definition))])
        local = api.linkage(definition) == LINKAGE_INTERNAL or any(kind_ == K_CLASS and self.defined_here(c) for _, kind_, c in scope)
        name = f'{self.label}#{qualified}' if local else qualified
        ctype = self.string(api.typeSpelling(api.unqualified(vtype)))
        self.constants[usr] = (name, '', 0, ctype, kind, text)
        if parent.kind not in (K_STRUCT, K_UNION, K_CLASS):
            # Its uses in rows' code read its entry: the constant itself may be read nowhere now.
            start = self.offset(api.rangeStart(api.extent(definition)))
            if start is not None and start not in self.unused_marked:
                self.unused_marked.add(start)
                self.edits.append((start, b'[[maybe_unused]] '))
        return usr

    def evaluated(self, expression, kind):
        """A constant expression's value as a number to write in the record (exact: a float's double reads back to the
        same float, a whole number as itself), or None when the compiler gives none."""
        api = self.api
        result = api.evaluate(expression)
        if not result:
            return None
        try:
            ekind = api.evalKind(result)
            if kind in (1, 2):
                if ekind == 2:
                    value = api.evalDouble(result)
                elif ekind == 1:
                    value = float(api.evalLongLong(result))
                else:
                    return None
                if value != value or value in (float('inf'), float('-inf')):
                    return None
                return repr(value)
            if ekind != 1:
                return None
            if api.evalIsUnsigned(result):
                return '%dull' % api.evalUnsigned(result)
            return '%dll' % api.evalLongLong(result)
        finally:
            api.evalDispose(result)

    def skip_table(self, why):
        self.table_skips[why] = self.table_skips.get(why, 0) + 1

    def reads_in(self, cursor, parents=()):
        """Every variable an initializer reads, into init_reads (by USR). Taking an address is no read (`&t[2]`, an
        array that becomes a pointer): an address stays a constant whether the table is const or not."""
        api = self.api
        if cursor.kind == K_DECL_REF_EXPR:
            target = api.referenced(cursor)
            if not api.isNull(target) and target.kind == K_VAR:
                address = any(p.kind == K_UNARY_OPERATOR and (self.text_of(p) or b'').lstrip().startswith(b'&')
                              for p in parents)
                if not address and api.canonicalType(api.type(target)).kind == T_CONSTANT_ARRAY:
                    # An array named alone becomes its address; subscripted, or a member of it, it is read.
                    up = [p for p in parents if p.kind not in (K_UNEXPOSED_EXPR, K_PAREN)]
                    address = not up or up[-1].kind not in (K_ARRAY_SUBSCRIPT, K_MEMBER_REF_EXPR)
                if not address:
                    self.init_reads.add(self.string(api.usr(target)))
        for child in self.children(cursor):
            self.reads_in(child, parents + (cursor,))

    def table_candidate(self, var):
        """A file-scope or class-static variable defined in this file: what its initializer reads, and, when it is a
        table of the game's data (an array with a size, or a plain record, with an initializer), a candidate row."""
        api = self.api
        initializer = api.varInitializer(var)
        if not api.isNull(initializer):
            self.reads_in(initializer)
        vtype = api.canonicalType(api.type(var))
        if vtype.kind not in (T_CONSTANT_ARRAY, T_RECORD):
            return
        if self.label.startswith(KERNEL_PREFIX):
            return self.skip_table("the kernel's own code")
        if api.isNull(initializer):
            return self.skip_table('no initializer (the game\'s state, not its data)')
        start = self.offset(api.rangeStart(api.extent(var)))
        at = self.offset(api.location(var))
        if start is None or at is None or at < start:
            return self.skip_table('a table a macro writes')
        head = self.text[start:at].decode('utf-8', 'replace')
        if re.search(r'\bconstexpr\b', head):
            return self.skip_table('a constexpr table (the language may use it as a constant)')
        if re.search(r'\b(allocate|section)\s*\(', head):
            # A record in a section the linker gathers (a marker, a registry's row): its place is its meaning.
            return self.skip_table('a record placed in a section')
        # What is written after the name (an implicit start, `T t;`, has an initializer cursor too, spanning the name).
        end = self.offset(api.rangeEnd(api.extent(var)))
        after = self.text[at:end] if end is not None else b''
        after = re.sub(rb'^\w+\s*(\[[^\]]*\]\s*)*', b'', after).strip()
        written = re.sub(rb'^=\s*', b'', after).strip()
        if not written or re.fullmatch(rb'\{\s*(0\s*)?\}|0|\(\s*\)', written):
            # Nothing written (a default member initializer's start, `{}`, `{0}`): the game's state, not its data.
            return self.skip_table('no values written (the game\'s state, not its data)')
        if api.tlsKind(var) != 0:
            return self.skip_table('a thread_local table')
        parent = api.semanticParent(var)
        element = vtype
        count = 1
        # The const of `const char* const t[]` may sit on the array type rather than on its element: any level.
        constant = bool(api.isConstType(vtype))
        while element.kind == T_CONSTANT_ARRAY:
            inner = api.canonicalType(api.elementType(element))
            size, inner_size = api.sizeOf(element), api.sizeOf(inner)
            if size <= 0 or inner_size <= 0:
                return self.skip_table('a table of no size')
            count *= size // inner_size
            element = inner
            constant = constant or bool(api.isConstType(element))
        if not api.isPOD(element):
            return self.skip_table('a table that is not plain data (a constructor, a virtual function)')
        constant = constant or bool(api.isConstType(element))
        if parent.kind in (K_STRUCT, K_UNION, K_CLASS):
            if api.access(var) in (2, 3):
                return self.skip_table("a class's private table")
            if constant:
                return self.skip_table("a class's const table (its header declares it const)")
        elif constant and not api.equalCursors(api.canonicalCursor(var), var):
            # Declared before (`extern const T t[];` in a header): those declarations say const too.
            return self.skip_table('a const table declared before its definition')
        scope = self.scope(var)
        if scope is None:
            return self.skip_table('a table in a template')
        named = [n for n, _, _ in scope if n]
        spelled = self.string(api.spelling(var))
        qualified = '::'.join(named + [spelled])
        local = api.linkage(var) == LINKAGE_INTERNAL or any(kind == K_CLASS and self.defined_here(c) for _, kind, c in scope)
        anonymous = any(n == '' and kind == K_NAMESPACE for n, kind, _ in scope)
        consts = []
        if constant:
            # The object's own const: after the last * at the top level (`const char* const t[]`), else every const
            # written before the name (`const T t[]`, `T const t[]`). One that comes through a typedef is not written.
            depth, last_star = 0, -1
            for i, c in enumerate(head):
                if c in '<(':
                    depth += 1
                elif c in '>)':
                    depth -= 1
                elif c == '*' and depth == 0:
                    last_star = i
            for m in re.finditer(r'\bconst\b[ \t]*', head):
                if m.start() > last_star and not head[:m.start()].count('<') > head[:m.start()].count('>'):
                    consts.append((start + len(head[:m.start()].encode('utf-8')), start + len(head[:m.end()].encode('utf-8'))))
            if not consts:
                return self.skip_table('a const table whose const comes through a typedef')
        keys = self.table_keys(initializer, count) if vtype.kind == T_CONSTANT_ARRAY else None
        self.table_candidates.append({
            'keys': keys,
            'usr': self.string(api.usr(var)), 'name': f'{self.label}#{qualified}' if local else qualified,
            'expr': '::' + qualified, 'type': self.string(api.typeSpelling(api.unqualified(element))),
            'count': count, 'size': api.sizeOf(vtype), 'line': self.line(var), 'const': constant, 'consts': consts,
            'start': start,
            'static': (constant and parent.kind not in (K_STRUCT, K_UNION, K_CLASS) and not anonymous
                       and not re.search(r'\b(static|extern)\b', head))})

    def table_rows(self):
        """The candidates no file-scope initializer reads, as rows; each const one writable in the copy."""
        # Two declarators of one declaration (`const T a[] = ..., b[] = ...;`) share its const: when an initializer
        # reads either, both stay as they are; else the const goes once.
        kept_spans = {span for t in self.table_candidates if t['usr'] in self.init_reads for span in t['consts']}
        done = set()
        for t in self.table_candidates:
            if t['usr'] in self.init_reads:
                self.skip_table('a table a static\'s initializer reads (it would start at run time)')
                continue
            if any(span in kept_spans for span in t['consts']):
                self.skip_table('a table declared together with one a static\'s initializer reads')
                continue
            for a, b in t['consts']:
                if (a, b) in done:
                    continue
                done.add((a, b))
                self.replaces.append((a, b, b''))
            # Namespace-scope const meant internal linkage: `static`, at the declaration's head, keeps it so (once for
            # a declaration of several declarators).
            if t['static'] and ('static', t['start']) not in done:
                done.add(('static', t['start']))
                self.replaces.append((t['start'], t['start'], b'static '))
            row = {k: t[k] for k in ('name', 'type', 'count', 'size', 'line', 'const', 'expr')}
            if t['keys'] is not None:
                row['keys'] = t['keys']
            self.tables.append(row)

    def table_keys(self, initializer, count):
        """The self-description's keys of an array table: each row's string, when every one of the `count`
        rows is written and each is a plain string literal or a braced row whose first value is one (the event flags'
        names, the factory's object names); else None. A literal with an escape, or one a macro writes, makes None."""
        def bare(cursor):
            while cursor.kind in (K_UNEXPOSED_EXPR, K_PAREN):
                inner = self.children(cursor)
                if len(inner) != 1:
                    break
                cursor = inner[0]
            return cursor
        top = bare(initializer)
        if top.kind != K_INIT_LIST:
            return None
        rows = self.children(top)
        if len(rows) != count:
            return None
        keys = []
        for row in rows:
            row = bare(row)
            if row.kind == K_INIT_LIST:
                values = self.children(row)
                if not values:
                    return None
                row = bare(values[0])
            if row.kind != K_STRING_LITERAL:
                return None
            written = self.text_of(row)
            match = re.fullmatch(rb'"([^"\\]*)"', written) if written is not None else None
            if match is None:
                return None
            keys.append(match.group(1).decode('utf-8', 'replace'))
        return keys

    def literal_cursor(self, cursor):
        """The number an initializer is, through implicit conversions and parentheses, a minus allowed; None when it
        is anything else."""
        while cursor.kind in (K_UNEXPOSED_EXPR, K_PAREN):
            inner = self.children(cursor)
            if len(inner) != 1:
                return None
            cursor = inner[0]
        if cursor.kind == K_UNARY_OPERATOR and (self.text_of(cursor) or b'').startswith(b'-'):
            inner = self.children(cursor)
            return self.literal_cursor(inner[0]) if len(inner) == 1 else None
        return cursor if cursor.kind in (K_INTEGER_LITERAL, K_FLOATING_LITERAL) else None

    def number_code(self):
        """The copy's numbers and tables: the numbers' record before the source, each number's uses replaced, each
        const table made writable, the rows after it."""
        self.table_rows()
        if not self.numbers and not self.tables:
            return b'', b''
        head = b''
        lines = ['', "// The numbers and tables of this unit by name (tools/lumacore/instrument.py, 1.5).", 'namespace {']
        if self.numbers:
            members = ' '.join(f'{n["type"]} v{i};' for i, n in enumerate(self.numbers))
            values = ', '.join(f'({n["type"]})({n["value"]})' for n in self.numbers)
            head = (f'namespace {{ struct LumaNumbers {{ {members} }} luma_numbers = {{ {values} }}; }}\n').encode()
            for start, end, number in self.number_uses:
                i = self.number_index[number]
                self.replaces.append((start, end, f'(({self.numbers[i]["type"]})luma_numbers.v{i})'.encode()))
            rows = ',\n'.join(f'    {{{quote(n["name"])}, {quote(n["signature"])}, {n["place"]}u, {n["kind"]}u, '
                              f'&luma_numbers.v{i}}}' for i, n in enumerate(self.numbers))
            lines.append(f'const ::luma::Number luma_number_rows[] = {{\n{rows}\n}};')
        if self.tables:
            rows = ',\n'.join(f'    {{{quote(t["name"])}, {quote(t["type"])}, (void*)&{t["expr"]}, '
                              f'(unsigned)sizeof({t["expr"]}), {t["count"]}u}}' for t in self.tables)
            lines.append(f'const ::luma::Table luma_table_rows[] = {{\n{rows}\n}};')
        lines.append(f'LUMA_NUMBERS_SECTION const ::luma::Numbers luma_numbers_unit = {{{quote(self.label)}, '
                     f'{"luma_number_rows" if self.numbers else "nullptr"}, {"luma_table_rows" if self.tables else "nullptr"}, '
                     f'{len(self.numbers)}u, {len(self.tables)}u}};')
        lines.append('}')
        return head, ('\n'.join(lines) + '\n').encode()

    def identity(self, cursor):
        """The row name and signature function() gives a function, whether this unit defines it or not (an overridden
        one); None when its scope or a type has no name."""
        api = self.api
        scope = self.scope(cursor)
        if scope is None:
            return None
        qualified = '::'.join([name for name, _, _ in scope if name] + [self.string(api.spelling(cursor))])
        member_of = bool(scope) and scope[-1][1] == K_CLASS and cursor.kind != K_FUNCTION
        local = api.linkage(cursor) == LINKAGE_INTERNAL or any(kind == K_CLASS and self.defined_here(c) for _, kind, c in scope)
        if local and self.label is None:
            return None  # gen_types' header pass: a unit's own function is named by its file, which that pass has not
        name = f'{self.label}#{qualified}' if local else qualified
        fntype = api.type(cursor)
        texts = [self.type_text(api.argType(fntype, i)) for i in range(api.numArgs(cursor))]
        if None in texts:
            return None
        if api.variadic(fntype):
            texts.append('...')  # varargs.md section 3: the signature is written with its `...`
        if cursor.kind in (K_CONSTRUCTOR, K_DESTRUCTOR):
            return name, f'({", ".join(texts)})'
        result = self.type_text(api.resultType(fntype))
        if result is None:
            return None
        const = member_of and not api.isStatic(cursor) and bool(api.isConst(cursor))
        return name, f'{result}({", ".join(texts)})' + (' const' if const else '')

    def function_facts(self, types):
        """Each row's facts (OUTPUT.functions); types: gen_types.Reader, which names records as the types file does."""
        api = self.api
        for cursor, name, signature, role in self.facts:
            owner = None if role == 'free' else types.name(api.semanticParent(cursor))
            overrides = []
            found, count = POINTER(CXCursor)(), c_uint()
            api.overridden(cursor, byref(found), byref(count))
            for i in range(count.value):
                base = CXCursor.from_buffer_copy(found[i])
                known = self.identity(base)
                if known is None:
                    # A template instance's function: the instance's name in the types file, the same signature rule.
                    record = types.name(api.semanticParent(base))
                    rest = self.identity_signature(base)
                    known = (f'{record}::{self.string(api.spelling(base))}', rest) if record and rest else (None, None)
                overrides.append({'name': known[0], 'signature': known[1]})
            if count.value:
                api.disposeOverridden(found)
            member = role in ('method', 'constructor', 'destructor')
            self.functions.append({
                'name': name, 'signature': signature, 'kind': role, 'owner': owner,
                'virtual': member and bool(api.isVirtual(cursor)), 'pure': member and bool(api.isPure(cursor)),
                'const': role == 'method' and bool(api.isConst(cursor)), 'overrides': overrides,
                'marks': self.marks_of(cursor), 'texts': self.text_facts(cursor, types)})
        self.text_helper_facts(types)

    def text_helper_facts(self, types):
        """N-4002: the text facts (text_facts) of each function with no row of this unit's that it sees defined and a
        text may reach (OUTPUT.texts): each one a text is handed to (a header's inline function, a static one; and in
        turn each one those hand it to), and each override defined outside this file (a header's): a call through its
        base may reach it, so prove_text_in reads it as one of the base's overriders. A class template's own functions
        are not read (their instances are), nor a system header's (the C library's: TEXT_READERS knows those it may
        read)."""
        api = self.api
        seen = {(name, signature) for _, name, signature, _ in self.facts}
        found = []

        def overrides(cursor):
            for child in self.children(cursor):
                if child.kind in (K_METHOD, K_DESTRUCTOR):
                    if api.isVirtual(child) and api.isDefinition(child) and not self.in_main(child):
                        found.append(child)
                elif child.kind in SCOPES and not api.inSystem(api.location(child)):
                    scope = self.scope(child)
                    if scope is not None and not (scope and scope[0][0] == 'std'):
                        overrides(child)

        overrides(api.cursor(self.tu))
        done = 0
        while True:
            todo = [api.definition(c) for c in self.text_calls[done:]] + found
            done, found = len(self.text_calls), []
            if not todo:
                return
            for body in todo:
                if api.isNull(body) or not api.isDefinition(body) or api.inSystem(api.location(body)):
                    continue
                ident = self.text_identity(body)
                if ident is None or ident in seen:
                    continue
                seen.add(ident)
                texts = self.text_facts(body, types)
                if texts is not None:
                    self.text_helpers.append({'name': ident[0], 'signature': ident[1], 'texts': texts})

    def text_identity(self, cursor):
        """identity(), or for a member function of a class template's instance (no row; the text proof follows its
        instantiated body, as libclang gives it) the instance's name in the types file and identity_signature()."""
        known = self.identity(cursor)
        if known is not None or self.text_types is None:
            return known
        api = self.api
        parent = api.semanticParent(cursor)
        if parent.kind not in (K_STRUCT, K_UNION, K_CLASS) or api.isNull(api.specialized(parent)):
            return None
        record = self.text_types.name(parent)
        rest = self.identity_signature(cursor)
        return (f'{record}::{self.string(api.spelling(cursor))}', rest) if record and rest else None

    def text_facts(self, cursor, types):
        """N-4002: None for a row with no `const char *` parameter; else {"params": TextUses' facts, "bases": every
        function it overrides, through every level ([name, signature]; gen_types.py's prove_text_in reads a call
        through any of them as able to reach this one)."""
        self.text_types = types
        params = TextUses(self, cursor).facts()
        if all(p is None for p in params):
            return None
        api = self.api
        bases, seen, todo = [], set(), [cursor]
        while todo:
            found, count = POINTER(CXCursor)(), c_uint()
            api.overridden(todo.pop(), byref(found), byref(count))
            for i in range(count.value):
                base = CXCursor.from_buffer_copy(found[i])
                known = self.identity(base)
                if known is None:
                    record = types.name(api.semanticParent(base))
                    rest = self.identity_signature(base)
                    known = (f'{record}::{self.string(api.spelling(base))}', rest) if record and rest else None
                if known is not None and known not in seen:
                    seen.add(known)
                    bases.append(list(known))
                todo.append(base)
            if count.value:
                api.disposeOverridden(found)
        return {'params': params, 'bases': bases}

    # Places (docs/modding/concepts/the-game-description.md; the cook reads a stage's placement arguments by name): what
    # each function this unit gives a row does with a placement iterator, read from its body, nothing matched by name:
    #   reads    each MR::getPlacementArgN{NoInit,WithInit}(iter, &target): the argument, the overload's type, the field
    #            or local it sets (as written), the line;
    #   helpers  each call to another function taking a placement iterator (getDomeIdFromArg0(rIter)): placement.py
    #            gives the caller that function's reads, with no target.
    # And, in NameObjFactory.cpp, the factory's rows: each name with the class its creator makes.
    def places(self, types):
        api = self.api
        for cursor, name, signature, role in self.facts:
            if name.startswith('MR::getPlacementArg'):
                continue  # the readers themselves (PlacementUtil.cpp): their calls are the reads
            reads, helpers, news = [], [], []

            def visit(child, _parent, _data, reads=reads, helpers=helpers, news=news):
                c = CXCursor.from_buffer_copy(child)
                if c.kind == K_CALL:
                    self.place_call(c, reads, helpers)
                elif c.kind == K_NEW:
                    t = api.type(c)
                    made = self.type_text(api.pointeeType(t)) if t.kind == T_POINTER else None
                    if made not in news:
                        news.append(made)
                return 2  # recurse

            api.visit(cursor, VISITOR(visit), None)
            if reads or helpers:
                owner = None if role == 'free' else types.name(api.semanticParent(cursor))
                self.places_part['functions'].append({
                    'name': name, 'signature': signature, 'owner': owner, 'file': self.label, 'line': self.line(cursor),
                    'reads': reads, 'helpers': helpers})
            # A free function that news one class (MR::createSuperSpinDriverPink, defined beside its class): the class a
            # factory row with it as creator makes, when the factory's own unit cannot see its body (placement.py).
            if role == 'free' and len(news) == 1 and news[0] is not None:
                self.places_part.setdefault('makers', {})[name] = news[0]
        if self.label.endswith('NameObj/NameObjFactory.cpp'):
            self.places_part['factory'] = self.factory_rows(api.cursor(self.tu))

    # Needs (M2, the audit's design note "marking every function with what it needs"): for each row, the functions it
    # calls and the game's scene objects it reads, each with how its result is used. A pointer the function uses
    # without a test is `deref`; one it gives back is `returned`; one it tests first (compares, a condition, an earlier
    # `if (...) return;` that names it) is `tested`. A use the rules do not place is `deref`: the pass marks more, never
    # less. gen_types.py closes these over the whole game (needs, null_when).
    #   calls  [{"name", "signature", "use", "line", "guards"}]: each callee with a row, once per use and guards; guards
    #          (left out when none): the ids of the scene objects a test of MR::isExistSceneObj (or of the object) on the
    #          way to the call names, as for a root's `checked`
    #   roots  [{"id", "use", "checked", "line"}]: each MR::getSceneObj<T>(id), by the id's enum constant without
    #          SceneObj_; checked: under a test of MR::isExistSceneObj with the same id
    def needs_facts(self):
        self.needs = []
        for cursor, name, signature, _role in self.facts:
            calls, roots, made = {}, {}, {}
            Needs(self, calls, roots, made).go(cursor, [])
            self.needs.append({
                'name': name, 'signature': signature,
                'calls': [dict({'name': n, 'signature': sg, 'use': u, 'line': ln}, **({'guards': list(g)} if g else {}))
                          for (n, sg, u, g), ln in calls.items()],
                'roots': [{'id': i, 'use': u, 'checked': c, 'line': ln} for (i, u, c), ln in roots.items()],
                'made': [{'id': i, 'line': ln} for i, ln in made.items()]})

    def leaves(self, statement):
        """A statement that always leaves its block: return, break, continue, or a block that ends in one."""
        if statement.kind in (K_RETURN, K_CONTINUE, K_BREAK):
            return True
        if statement.kind == K_COMPOUND:
            kids = self.children(statement)
            return bool(kids) and self.leaves(kids[-1])
        return False

    def scene_obj_id(self, argument):
        """The SceneObj_ constant an id argument names (MarioHolder for SceneObj_MarioHolder), or None."""
        c = self.bare(argument)
        if c.kind == K_DECL_REF_EXPR:
            name = self.string(self.api.spelling(self.api.referenced(c)))
            if name.startswith('SceneObj_'):
                return name[len('SceneObj_'):]
        return None

    def placement_iter(self, t):
        """A parameter of the placement iterator's type (TableIter, by reference or pointer, const or not)."""
        api = self.api
        if t.kind in (T_LVALUE, T_RVALUE, T_POINTER):
            t = api.pointeeType(t)
        return self.string(api.typeSpelling(api.unqualified(api.canonicalType(t)))) in ('TableIter', 'JMapInfoIter')

    def place_call(self, call, reads, helpers):
        api = self.api
        target = api.referenced(call)
        if api.isNull(target) or target.kind not in FUNCTIONS:
            return
        fntype = api.type(target)
        count = api.numArgs(target)
        if not any(self.placement_iter(api.argType(fntype, i)) for i in range(max(count, 0))):
            return
        spelling = self.string(api.spelling(target))
        scope = self.scope(target)
        # MR::getPlacementArgN{NoInit,WithInit}(iter, &v), and the by-name form MR::getPlacementArgNoInit(iter, "Obj_arg0"
        # or another field's name, &v): `field` is the stage file's column, `arg` its number when it is Obj_argN.
        read = re.fullmatch(r'getPlacementArg([0-7]?)(NoInit|WithInit)', spelling)
        if read and scope is not None and [n for n, _, _ in scope] == ['MR'] and count == (2 if read.group(1) else 3):
            column = 'Obj_arg' + read.group(1) if read.group(1) else self.place_literal(api.argument(call, 1))
            numbered = re.fullmatch(r'Obj_arg([0-7])', column or '')
            field, local, written = self.place_target(api.argument(call, count - 1))
            reads.append({'arg': int(numbered.group(1)) if numbered else None, 'field': column,
                          'type': self.place_type(api.argType(fntype, count - 1)),
                          'with_init': read.group(2) == 'WithInit', 'target': field, 'local': local, 'written': written,
                          'line': self.line(call)})
            return
        ident = self.identity(target)
        if ident is not None and not any(h['name'] == ident[0] and h['signature'] == ident[1] for h in helpers):
            helpers.append({'name': ident[0], 'signature': ident[1], 'line': self.line(call)})

    def place_literal(self, argument):
        """A string literal argument's text (a column's name); None for anything else (a variable)."""
        c = self.bare(argument)
        if c.kind != K_STRING_LITERAL:
            return None
        try:
            return json.loads(self.string(self.api.spelling(c)))
        except ValueError:
            return None

    def place_type(self, t):
        """The overload's value type: s32, f32 or bool (another is named as clang spells it)."""
        api = self.api
        value = api.canonicalType(api.pointeeType(t))
        if value.kind == T_FLOAT:
            return 'f32'
        if value.kind == 3:  # CXType_Bool
            return 'bool'
        if value.kind in T_INTEGERS:
            return 's32'
        return self.string(api.typeSpelling(value))

    def bare(self, cursor):
        """An expression without its parentheses, casts and the compiler's unexposed wrappers."""
        while cursor.kind in (K_UNEXPOSED_EXPR, K_PAREN) or cursor.kind in K_CASTS:
            inner = [c for c in self.children(cursor) if c.kind != K_TYPE_REF]
            if len(inner) != 1:
                break
            cursor = inner[0]
        return cursor

    def place_target(self, argument):
        """What a read sets: (field, None, text) for &mField or &this->mField, (None, local, text) for a local or a
        parameter (&value, pOut), (None, None, text) for anything else (&mArgs[1], a call). text: the argument as
        written, when it is in this file and not made by a macro."""
        api = self.api
        written = None
        start, end = self.offset(api.rangeStart(api.extent(argument))), self.offset(api.rangeEnd(api.extent(argument)))
        if start is not None and end is not None and end > start:
            written = self.text[start:end].decode('utf-8', 'replace')
        c = self.bare(argument)
        if c.kind == K_UNARY_OPERATOR:
            inner = self.children(c)
            if len(inner) == 1:
                c = self.bare(inner[0])
        if c.kind == K_MEMBER_REF_EXPR:
            return self.string(api.spelling(c)), None, written
        if c.kind == K_DECL_REF_EXPR:
            ref = api.referenced(c)
            if not api.isNull(ref) and ref.kind in (K_VAR, K_PARM):
                return None, self.string(api.spelling(c)), written
        return None, None, written

    def factory_rows(self, cursor):
        """NameObjFactory.cpp's cCreateTable: [{name, class, creator}] in its order. A creator that is a template
        instance (createNameObj<Kuribo>) makes its argument's class; a function (MR::createSuperSpinDriverPink) the
        one class its body news, when its body is in this unit; else class is null."""
        api = self.api
        table = []

        def find(c):
            for child in self.children(c):
                if child.kind == K_VAR and self.string(api.spelling(child)) == 'cCreateTable' and self.in_main(child):
                    table.append(child)
                elif child.kind in SCOPES:
                    find(child)

        find(cursor)
        if len(table) != 1:
            sys.exit(f'instrument.py: {self.source}: {len(table)} cCreateTable definitions, not one')
        init = [c for c in self.children(table[0]) if c.kind == K_INIT_LIST]
        if len(init) != 1:
            sys.exit(f'instrument.py: {self.source}: cCreateTable has no initializer list')
        rows = []
        for entry in self.children(init[0]):
            entry = self.bare(entry)
            parts = [self.bare(c) for c in self.children(entry)] if entry.kind == K_INIT_LIST else []
            if len(parts) != 2 or parts[0].kind != K_STRING_LITERAL:
                sys.exit(f'instrument.py: {self.source}:{self.line(entry)}: a cCreateTable row is not {{"name", creator}}')
            name = json.loads(self.string(api.spelling(parts[0])))
            ref = api.referenced(parts[1]) if parts[1].kind == K_DECL_REF_EXPR else None
            if ref is not None and not api.isNull(ref) and ref.kind == K_OVERLOADED_REF:
                # A template named with its arguments (createNameObj< Kuribo >): libclang gives the name's overload set;
                # the argument is the expression's one type reference, as the compiler resolved it.
                types_named = [c for c in self.children(parts[1]) if c.kind == K_TYPE_REF]
                if len(types_named) != 1:
                    sys.exit(f'instrument.py: {self.source}:{self.line(entry)}: the creator of {name} names {len(types_named)} types')
                made = self.type_text(api.type(types_named[0]))
                rows.append({'name': name, 'class': made, 'creator': f'{self.string(api.spelling(ref))}<{made}>'})
                continue
            if ref is None or api.isNull(ref) or ref.kind not in FUNCTIONS:
                sys.exit(f'instrument.py: {self.source}:{self.line(entry)}: {name}\'s creator is no function')
            rows.append(self.factory_row(name, ref))
        return rows

    def factory_row(self, name, creator):
        api = self.api
        made = None
        if api.templateArgCount(creator) == 1:
            made = self.type_text(api.templateArgType(creator, 0))
            label = f'{self.string(api.spelling(creator))}<{made}>'
            return {'name': name, 'class': made, 'creator': label}
        ident = self.identity(creator)
        label = ident[0] if ident else self.string(api.spelling(creator))
        body = api.definition(creator)
        if not api.isNull(body):
            news = []

            def visit(child, _parent, _data):
                c = CXCursor.from_buffer_copy(child)
                if c.kind == K_NEW:
                    t = api.type(c)
                    made_type = self.type_text(api.pointeeType(t)) if t.kind == T_POINTER else None
                    if made_type not in news:
                        news.append(made_type)
                return 2

            api.visit(body, VISITOR(visit), None)
            if len(news) == 1:
                made = news[0]
        return {'name': name, 'class': made, 'creator': label}

    # game-description.md: the parameter marks of Game/LumaMarks.hpp. Each expands to nothing, so the
    # declarations do not show them; the parse's detailed preprocessing record keeps each expansion with its place.
    def spelled(self, location):
        """(file, offset, line) where a location is written."""
        file, line, column, offset = c_void_p(), c_uint(), c_uint(), c_uint()
        self.api.spellingLocation(location, byref(file), byref(line), byref(column), byref(offset))
        return file.value, offset.value, line.value

    def file_name(self, file):
        names = self.__dict__.setdefault('file_names', {})
        if file not in names:
            names[file] = self.string(self.api.fileName(file)).replace('\\', '/') if file else '(no file)'
        return names[file]

    def declarations(self, cursor, found):
        """Every function declaration the unit sees, headers' included (not inside function bodies)."""
        for c in self.children(cursor):
            if c.kind in FUNCTIONS or c.kind == K_FUNCTION_TEMPLATE:
                found.append(c)
            elif c.kind in SCOPES or c.kind in (K_CLASS_TEMPLATE, K_CLASS_PARTIAL, K_FRIEND):
                self.declarations(c, found)
        return found

    def read_marks(self):
        """Each LUMA_ mark bound to the parameter it is written in: after the function's name or the previous
        parameter, up to the end of this one (`LUMA_OUT Vec3f* p`, `const LUMA_OUT Vec3f* p`); checked; merged over a
        function's declarations, an unmarked parameter taking the marked one's. self.marks: hash of a canonical
        declaration -> [(canonical, one entry per parameter)]. A mark written before a field (after the previous member,
        up to the field's name: `LUMA_NULLABLE LiveActor* mHost;`) is the field's (N-4004): self.field_marks, the
        (file, offset of the name) of each field marked LUMA_NULLABLE. Stops, naming the file and line, on a mark that
        marks no parameter or field, a mark of the wrong form, or two declarations marking one parameter differently."""
        api = self.api
        self.marks = {}
        self.field_marks = set()
        found = self.mark_expansions()
        if not found:
            return
        starts = {file: [m[0] for m in marks] for file, marks in found.items()}
        bound = set()
        self.bind_field_marks(api.cursor(self.tu), found, bound)
        self.bind_parameter_marks(found, starts, bound)

    def read_field_marks(self):
        """gen_types.py's header pass: the fields' marks only (read_marks' self.field_marks); a function's marks are the
        unit pass's, which sees each template's instances."""
        self.field_marks = set()
        found = self.mark_expansions()
        if found:
            self.bind_field_marks(self.api.cursor(self.tu), found, set())

    def mark_expansions(self):
        """Every LUMA_ mark the unit writes, checked as LumaMarks.hpp's and written outside a macro: file -> [(start, end,
        line, name, argument)], in the order written."""
        api = self.api
        self.marks_in_macros()
        found = {}
        texts = {}
        for c in self.children(api.cursor(self.tu)):
            if c.kind != K_MACRO_EXPANSION:
                continue
            name = self.string(api.spelling(c))
            if name not in MARKS:
                continue
            extent = api.extent(c)
            file, start, line = self.spelled(api.rangeStart(extent))
            end_file, end, _ = self.spelled(api.rangeEnd(extent))
            where = f'{self.file_name(file)}:{line}'
            definition = api.referenced(c)
            if api.isNull(definition) or not self.file_name(self.spelled(api.location(definition))[0]).endswith(
                    '/Game/LumaMarks.hpp'):
                sys.exit(f'instrument.py: {where}: {name} is not the mark native/petari/include/Game/LumaMarks.hpp '
                         'defines')
            if not file or end_file != file:
                sys.exit(f'instrument.py: {where}: {name} is written inside a macro: a mark is written in the declaration')
            argument = None
            if name in ('LUMA_COUNT', 'LUMA_COUNT_FIXED'):
                if file not in texts:
                    texts[file] = pathlib.Path(self.file_name(file)).read_bytes()
                written = texts[file][start:end].decode('utf-8', 'replace')
                match = re.fullmatch(re.escape(name) + r'\s*\(\s*([^()]*?)\s*\)', written, re.S)
                if match is None:
                    sys.exit(f'instrument.py: {where}: {name} is written "{written}": one argument in parentheses')
                argument = match.group(1)
            found.setdefault(file, []).append((start, end, line, name, argument))
        for marks in found.values():
            marks.sort()
        return found

    def bind_parameter_marks(self, found, starts, bound):
        api = self.api
        templates = []  # (file, start, end) of each function template's declaration
        for d in self.declarations(api.cursor(self.tu), []):
            if d.kind == K_FUNCTION_TEMPLATE:
                extent = api.extent(d)
                file, start, _ = self.spelled(api.rangeStart(extent))
                templates.append((file, start, self.spelled(api.rangeEnd(extent))[1]))
                continue
            file, low, line = self.spelled(api.location(d))
            if file not in found:
                continue
            count = api.numArgs(d)
            ends = []
            for i in range(max(count, 0)):
                extent = api.extent(api.argument(d, i))
                if self.spelled(api.rangeStart(extent))[0] != file or self.spelled(api.rangeEnd(extent))[0] != file:
                    break  # a parameter a macro writes: no mark can be bound to it
                ends.append(self.spelled(api.rangeEnd(extent))[1])
            if not ends or len(ends) != count:
                continue
            at = bisect.bisect_left(starts[file], low)
            if at == len(starts[file]) or starts[file][at] >= ends[-1]:
                continue  # no mark between the name and the last parameter's end
            marks = found[file]
            per = [[] for _ in range(count)]
            for i, end in enumerate(ends):
                while at < len(marks) and marks[at][0] < end:
                    start, mark_end, mark_line, name, argument = marks[at]
                    if mark_end <= end:
                        per[i].append((name, argument, mark_line))
                        bound.add((file, start))
                    at += 1
            if not any(per):
                continue
            if self.scope(d) is None:
                first = next(p for p in per if p)
                sys.exit(f'instrument.py: {self.file_name(file)}:{first[0][2]}: {first[0][0]} is on a function in a '
                         'template or an unnamed class: no row carries its marks')
            entries = [self.mark_entry(d, i, per[i], file) for i in range(count)]
            canonical = api.canonical_cursor(d)
            bucket = self.marks.setdefault(api.hashCursor(canonical), [])
            group = next((g for g in bucket if api.equalCursors(g[0], canonical)), None)
            if group is None:
                bucket.append((canonical, entries, [(self.file_name(file), line)] * count))
                continue
            _, merged, places = group
            for i, entry in enumerate(entries):
                if entry is None:
                    continue
                if merged[i] is not None and merged[i] != entry:
                    sys.exit(f'instrument.py: {places[i][0]}:{places[i][1]} and {self.file_name(file)}:{line}: '
                             f'{self.string(api.spelling(d))} parameter {i + 1} is marked {mark_text(merged[i])} in '
                             f'one declaration and {mark_text(entry)} in the other')
                merged[i], places[i] = entry, (self.file_name(file), line)
        for file, marks in found.items():
            for start, _, line, name, _ in marks:
                if (file, start) in bound:
                    continue
                where = f'{self.file_name(file)}:{line}'
                if any(f == file and s <= start < e for f, s, e in templates):
                    sys.exit(f'instrument.py: {where}: {name} is on a function template: no row carries its marks')
                sys.exit(f'instrument.py: {where}: {name} marks no parameter or field (a mark is written before a '
                         'parameter\'s type in a function\'s declaration, or a field\'s)')

    def bind_field_marks(self, cursor, found, bound):
        """The marks written before a field: after the previous member (or the record's name), up to the field's name.
        A field takes LUMA_NULLABLE only, on a pointer: the game reads it only after testing it, so a mod may store null
        there (the compiler's field rule, M-123)."""
        api = self.api
        for c in self.children(cursor):
            if c.kind in (K_STRUCT, K_UNION, K_CLASS, K_CLASS_TEMPLATE, K_CLASS_PARTIAL):
                file, low, _ = self.spelled(api.location(c))
                for member in self.children(c):
                    if member.kind == K_FIELD:
                        at_file, at, line = self.spelled(api.location(member))
                        if at_file == file and file in found:
                            names = [m for m in found[file] if low <= m[0] and m[1] <= at and (file, m[0]) not in bound]
                            if names:
                                self.field_mark(c, member, names, file, line)
                                bound.update((file, m[0]) for m in names)
                    end_file, end, _ = self.spelled(api.rangeEnd(api.extent(member)))
                    if end_file == file:
                        low = max(low, end)
                self.bind_field_marks(c, found, bound)
            elif c.kind in SCOPES:
                self.bind_field_marks(c, found, bound)

    def field_mark(self, record, member, names, file, line):
        api = self.api
        where = f'{self.file_name(file)}:{names[0][2]}'
        field = f'{self.string(api.spelling(record))}::{self.string(api.spelling(member))}'
        written = [m[3] for m in names]
        if any(name != 'LUMA_NULLABLE' for name in written):
            other = next(name for name in written if name != 'LUMA_NULLABLE')
            sys.exit(f'instrument.py: {where}: {other} on the field {field}: a field takes LUMA_NULLABLE only')
        if len(written) > 1:
            sys.exit(f'instrument.py: {where}: LUMA_NULLABLE twice on the field {field}')
        declared = api.type(member)
        if api.canonical(declared).kind != T_POINTER:
            sys.exit(f'instrument.py: {where}: LUMA_NULLABLE on the field {field} of type '
                     f'{self.string(api.typeSpelling(declared))}: a field mark takes a pointer')
        self.field_marks.add((self.file_name(file), self.spelled(api.location(member))[1]))

    def field_nullable(self, member):
        """Whether a field (any instance's: its location is the declaration's) is marked LUMA_NULLABLE."""
        file, at, _ = self.spelled(self.api.location(member))
        return bool(file) and (self.file_name(file), at) in getattr(self, 'field_marks', ())

    def marks_in_macros(self):
        """Stops on a #define whose own text names a mark (`#define OUT_VEC LUMA_OUT Vec3f*`): the preprocessing record
        keeps only the outermost expansion, so that mark would mark nothing, with no word. A mark in a macro's argument
        (`DECLARE(LUMA_OUT Vec3f*)`) is recorded and binds as written."""
        api = self.api
        files = []
        api.inclusions(self.tu, INCLUSION(lambda file, _stack, _depth, _data: files.append(file)), None)
        for file in files:
            size = ctypes.c_size_t()
            data = api.fileContents(self.tu, file, byref(size))
            if not data:
                continue
            text = ctypes.string_at(data, size.value)
            if b'LUMA_' not in text or self.file_name(file).endswith('/Game/LumaMarks.hpp'):
                continue
            for define in DEFINE.finditer(text):
                mark = MARK_WORD.search(COMMENT.sub(b' ', define.group(2)))
                if mark is not None:
                    line = text.count(b'\n', 0, define.start()) + 1
                    sys.exit(f'instrument.py: {self.file_name(file)}:{line}: {mark.group(0).decode()} is written inside a '
                             f'macro ({define.group(1).decode()}): a mark is written in the declaration itself')

    def mark_entry(self, d, i, names, file):
        """One parameter's marks as the functions file has them: None, or {"way", "count", "fixed", "nullable"}."""
        if not names:
            return None
        api = self.api
        parameter = api.argument(d, i)

        def stop(why):
            sys.exit(f'instrument.py: {self.file_name(file)}:{names[0][2]}: {self.string(api.spelling(d))} parameter '
                     f'{i + 1} ({self.string(api.spelling(parameter)) or "unnamed"}): {why}')

        written = [name for name, _, _ in names]
        for name in MARKS:
            if written.count(name) > 1:
                stop(f'{name} twice')
        ways = [name for name in written if name in WAYS]
        if len(ways) > 1:
            stop(f'two ways ({ways[0]} and {ways[1]})')
        way = ways[0] if ways else None
        arguments = {name: argument for name, argument, _ in names}
        count, fixed = 'LUMA_COUNT' in arguments, 'LUMA_COUNT_FIXED' in arguments
        if count and fixed:
            stop('LUMA_COUNT and LUMA_COUNT_FIXED on one parameter')
        for mark in ('LUMA_COUNT', 'LUMA_COUNT_FIXED', 'LUMA_NULLABLE'):
            if mark in arguments and way is None:
                stop(f'{mark} with no way (LUMA_IN, LUMA_OUT, LUMA_INOUT or LUMA_KEPT)')
            # A kept address may be null when the game reads it only when set (TalkMessageCtrl's balloon matrix); a
            # count says nothing of an address the game keeps.
            if mark != 'LUMA_NULLABLE' and mark in arguments and way == 'LUMA_KEPT':
                stop(f'{mark} with LUMA_KEPT')
        declared = api.type(parameter)
        pointer = api.canonical(declared)
        # An identity the game only compares (a gravity's host, calcGravityVector's pHost) and lets be null: LUMA_IN with
        # LUMA_NULLABLE on a `const void *`; a script passes none only (nothing of it is read). No other mark on void.
        if pointer.kind == T_POINTER and way == 'LUMA_IN' and 'LUMA_NULLABLE' in arguments and not count and not fixed:
            pointee = api.pointeeType(pointer)
            if api.canonical(pointee).kind == T_VOID and api.isConstType(pointee):
                return {'way': 'in', 'count': None, 'fixed': None, 'nullable': True}
        # A kept address is the game's to read later, whatever it points at (a matrix, a struct): the mark says only that
        # the caller keeps it alive. The other ways read or write values the mod sees, so those are numbers or vectors.
        if pointer.kind != T_POINTER or (way != 'LUMA_KEPT' and not self.markable(api.canonical(api.pointeeType(pointer)))):
            stop(f'{way} on a parameter of type {self.string(api.typeSpelling(declared))}: a mark takes a pointer to a '
                 'number of one width on every system (not char, long, wchar_t or long double), a vector or an enum')
        index = None
        if count:
            target = arguments['LUMA_COUNT']
            parameters = [self.string(api.spelling(api.argument(d, j))) for j in range(api.numArgs(d))]
            if not re.fullmatch(r'[A-Za-z_]\w*', target) or target not in parameters:
                stop(f'LUMA_COUNT({target}) names no parameter of this declaration')
            index = parameters.index(target)
            if index == i:
                stop(f'LUMA_COUNT({target}) names its own parameter')
            counted = api.argument(d, index)
            if api.canonical(api.type(counted)).kind not in T_INTEGERS:
                stop(f'LUMA_COUNT({target}) names a parameter of type '
                     f'{self.string(api.typeSpelling(api.type(counted)))}, not an integer of one width on every system')
        size = None
        if fixed:
            text = arguments['LUMA_COUNT_FIXED']
            if not re.fullmatch(r'[0-9]+', text) or not 1 <= int(text) <= 4096:
                stop(f'LUMA_COUNT_FIXED({text}): the count is a number from 1 to 4096')
            size = int(text)
        return {'way': way[len('LUMA_'):].lower(), 'count': index, 'fixed': size, 'nullable': 'LUMA_NULLABLE' in arguments}

    def markable(self, t):
        """A number LumaScript crosses (T_NUMBERS), an enum, or a vector: a record of 2 to 4 floats named x, y(, z(, w)),
        its bases' first (the lumascript-abi table's vec2, vec3, vec4 and quat), or a matrix row: f32[4], the pointee of
        MtxPtr, which LumaScript crosses as a mat34 (three rows)."""
        if t.kind in T_NUMBERS or t.kind == T_ENUM:
            return True
        api = self.api
        if t.kind == T_CONSTANT_ARRAY:
            element = api.canonical(api.elementType(t))
            return element.kind == T_FLOAT and api.sizeOf(t) == 4 * api.sizeOf(element)
        if t.kind != T_RECORD:
            return False
        names = []

        def flat(record):
            for base in api.members(api.visitBases, record):
                if not flat(api.canonical(api.type(base))):
                    return False
            for field in api.members(api.visitFields, record):
                if api.canonical(api.type(field)).kind != T_FLOAT:
                    return False
                names.append(self.string(api.spelling(field)))
            return True

        return flat(t) and names in (['x', 'y'], ['x', 'y', 'z'], ['x', 'y', 'z', 'w'])

    def marks_of(self, cursor):
        """A row's "marks": its function's merged list, or one null per parameter."""
        api = self.api
        count = max(api.numArgs(cursor), 0)
        if self.marks:
            canonical = api.canonical_cursor(cursor)
            for first, merged, _ in self.marks.get(api.hashCursor(canonical), []):
                if api.equalCursors(first, canonical):
                    return list(merged)
        return [None] * count

    def identity_signature(self, cursor):
        """identity()'s signature of a member function whose class has no scope a row can name (a template's instance)."""
        api = self.api
        fntype = api.type(cursor)
        texts = [self.type_text(api.argType(fntype, i)) for i in range(api.numArgs(cursor))]
        result = self.type_text(api.resultType(fntype))
        if None in texts or result is None:
            return None
        if api.variadic(fntype):
            texts.append('...')
        const = not api.isStatic(cursor) and bool(api.isConst(cursor))
        return f'{result}({", ".join(texts)})' + (' const' if const else '')

    def type_rows(self, types):
        """The unit pass's rows (types: gen_types.Reader after its unit-pass walk). A record written by a macro gets no
        friend; one that would need it (a member that is not public) stops the build, naming it."""
        api = self.api
        instances = []  # explicit instantiations: (name, file, line)
        closing = {}  # records named through a scope that is not public: name -> offset of their closing brace
        for key, cursor in types.cursors.items():
            if isinstance(key, tuple):
                # A static member that is not public is reached through its class's friend.
                parent = api.semanticParent(cursor)
                if types.api.access(cursor) in (2, 3) and parent.kind in (K_STRUCT, K_UNION, K_CLASS) and \
                        self.offset(api.rangeStart(api.extent(parent))) is None:
                    sys.exit(f'instrument.py: {self.source}: {key[1]} is not public and its class is written by a macro: '
                             'its row cannot name it')
                continue
            start = self.offset(api.rangeStart(api.extent(cursor)))
            end = self.offset(api.rangeEnd(api.extent(cursor)))
            if start is None or end is None:
                hidden = types.api.access(cursor) in (2, 3) or any(
                    f['access'] in ('private', 'protected') for f in types.records[key]['fields'])
                if hidden:
                    sys.exit(f'instrument.py: {self.source}: {key} is written by a macro and has members that are not '
                             'public: its row cannot name them')
                continue
            brace = self.text.find(b'{', start, end)
            if brace < 0 and not api.isNull(api.specialized(cursor)):
                # `template class X<T>;`: an instance of a header's template, the header pass's row
                file, line = types.where(cursor)
                instances.append((key, types.label(file), line))
                continue
            if brace < 0:
                sys.exit(f'instrument.py: {self.source}: no opening brace in the definition of {key}')
            if self.named_privately(cursor):
                # Its rows are its own static members (gen_types.py cpp_rows): declared before its closing brace.
                close = self.text.rfind(b'}', brace, end)
                if close < 0:
                    sys.exit(f'instrument.py: {self.source}: no closing brace in the definition of {key}')
                closing[key] = close
                continue
            self.edits.append((brace + 1, b' friend struct ::LumaUnitRows;'))
        for key, _, _ in instances:
            del types.records[key]
            del types.cursors[key]
        types.inside = set(closing)
        lines = types.cpp_rows(True)
        for key, close in closing.items():
            self.edits.append((close, types.inside_decls[key].encode()))
        self.types_part = types.unit_part()
        self.types_part['instances'] = [{'name': key, 'file': file, 'line': line} for key, file, line in instances]
        if types.row_count:
            self.types_head = b'#include <luma_types.h>\nnamespace { struct LumaUnitRows; }\n'
            self.types_tail = ('\n// The type rows of what only this unit names (tools/lumacore/gen_types.py, unit pass).\n'
                               '#pragma clang diagnostic push\n#pragma clang diagnostic ignored "-Winvalid-offsetof"\n' +
                               '\n'.join(lines) + '#pragma clang diagnostic pop\n').encode()

    def named_privately(self, cursor):
        """Whether a record's qualified name passes through a member of a class that is not public (A::B with B
        private in A): no code outside A's members may write it."""
        api = self.api
        while True:
            parent = api.semanticParent(cursor)
            if parent.kind not in (K_STRUCT, K_UNION, K_CLASS, K_CLASS_TEMPLATE, K_CLASS_PARTIAL):
                return False
            if api.access(cursor) in (2, 3):
                return True
            cursor = parent

    def write(self, output):
        numbers_head, numbers_tail = self.number_code()
        text = self.text
        # Insertions (at, b'...') and replacements (start, end, b'...'), the last first: none overlaps another.
        changes = [(at, at, added) for at, added in self.edits] + list(self.replaces)
        last = None
        for start, end, added in sorted(changes, key=lambda e: (e[0], e[1]), reverse=True):
            if last is not None and end > last:
                sys.exit(f'instrument.py: {self.source}: two changes overlap at offset {start}')
            text = text[:start] + added + text[end:]
            last = start
        marker = f'#include <luma_hook.h>\n#line 1 "{self.source.resolve().as_posix()}"\n'.encode()
        if (self.types_tail or numbers_tail) and not text.endswith(b'\n'):
            text += b'\n'
        write_if_changed(output, self.types_head + numbers_head + marker + text + self.types_tail + numbers_tail)
        tables = [{k: v for k, v in t.items() if k != 'expr'} for t in self.tables]
        write_if_changed(output + '.numbers', (json.dumps({'numbers': self.numbers, 'uses': len(self.number_uses),
                                                           'skipped': self.number_skips, 'tables': tables,
                                                           'tables_skipped': self.table_skips},
                                                          ensure_ascii=False) + '\n').encode('utf-8'))
        write_if_changed(output + '.types', (json.dumps(self.types_part, ensure_ascii=False) + '\n').encode('utf-8'))
        write_if_changed(output + '.rows', ('\n'.join(self.rows) + '\n' if self.rows else '').encode())
        write_if_changed(output + '.functions', (json.dumps(self.functions, ensure_ascii=False) + '\n').encode('utf-8'))
        write_if_changed(output + '.texts', (json.dumps(self.text_helpers, ensure_ascii=False) + '\n').encode('utf-8'))
        write_if_changed(output + '.places', (json.dumps(self.places_part, ensure_ascii=False) + '\n').encode('utf-8'))
        write_if_changed(output + '.needs', (json.dumps(self.needs, ensure_ascii=False) + '\n').encode('utf-8'))
        write_if_changed(output + '.left', ('\n'.join(self.left) + '\n' if self.left else '').encode())
        write_if_changed(output + '.globals', ''.join(name + '\n' for name in sorted(self.defines) if name).encode())


class Needs:
    """One row's walk for Unit.needs_facts."""

    def __init__(self, unit, calls, roots, made):
        self.unit, self.api = unit, unit.api
        self.calls, self.roots, self.made = calls, roots, made  # made: the ids MR::createSceneObj(id) makes here
        self.locals = {}  # a local's hash -> the subject its initializer or an assignment gave it
        self.cache = {}

    def subject(self, call):
        """What a call stands for: ('root', id) for MR::getSceneObj<T>(id) or MR::isExistSceneObj(id) ('?' when the id
        is not a SceneObj_ constant), ('made', id) for MR::createSceneObj(id) (which makes the object when it is not
        there), ('row', name, signature) for a callee with a row, None for anything else."""
        api, unit = self.api, self.unit
        target = api.referenced(call)
        if api.isNull(target) or target.kind not in FUNCTIONS:
            return None
        spelling = unit.string(api.spelling(target))
        if spelling in ('getSceneObj', 'isExistSceneObj', 'createSceneObj') and api.numArgs(call) >= 1:
            scope = unit.scope(target)
            if scope is not None and [n for n, _, _ in scope] == ['MR'] and (
                    spelling != 'getSceneObj' or not api.isNull(api.specialized(target))):
                return ('made' if spelling == 'createSceneObj' else 'root',
                        unit.scene_obj_id(api.argument(call, 0)) or '?')
        ident = unit.identity(target)
        return ('row',) + ident if ident is not None else None

    def held(self, ref):
        return self.locals.get(self.api.hashCursor(self.api.referenced(ref)))

    def mentions(self, cond):
        """The subjects a condition names: calls, and locals that hold one."""
        api = self.api
        key = api.hashCursor(cond)
        if key in self.cache:
            return self.cache[key]
        found = set()

        def take(c):
            if c.kind == K_CALL:
                subject = self.subject(c)
                if subject is not None:
                    found.add(subject)
            elif c.kind == K_DECL_REF_EXPR:
                held = self.held(c)
                if held is not None:
                    found.add(held)

        def visit(child, _parent, _data):
            take(CXCursor.from_buffer_copy(child))
            return 2

        take(cond)
        api.visit(cond, VISITOR(visit), None)
        self.cache[key] = found
        return found

    def guarded(self, subject, stack):
        """A test of `subject` on the way here: an enclosing if, loop or ?: whose condition names it (the use is in its
        body), or an earlier statement of an enclosing block, `if (...) return/break/continue;`, whose condition names
        it."""
        unit = self.unit
        for depth in range(len(stack) - 1, 0, -1):
            node, index = stack[depth - 1]
            if node.kind in (K_IF_STMT, K_WHILE, K_FOR, K_CONDITIONAL) and index > 0:
                kids = unit.children(node)
                if kids and subject in self.mentions(kids[0]):
                    return True
            elif node.kind == K_COMPOUND:
                for earlier in unit.children(node)[:index]:
                    if earlier.kind == K_IF_STMT:
                        parts = unit.children(earlier)
                        if len(parts) >= 2 and unit.leaves(parts[1]) and subject in self.mentions(parts[0]):
                            return True
        return False

    def guards(self, stack):
        """The scene objects tested on the way here, by the places `guarded` reads: their ids, sorted."""
        unit = self.unit
        found = set()

        def named(cond):
            found.update(s[1] for s in self.mentions(cond) if s[0] == 'root' and s[1] != '?')

        for depth in range(len(stack) - 1, 0, -1):
            node, index = stack[depth - 1]
            if node.kind in (K_IF_STMT, K_WHILE, K_FOR, K_CONDITIONAL) and index > 0:
                kids = unit.children(node)
                if kids:
                    named(kids[0])
            elif node.kind == K_COMPOUND:
                for earlier in unit.children(node)[:index]:
                    if earlier.kind == K_IF_STMT:
                        parts = unit.children(earlier)
                        if len(parts) >= 2 and unit.leaves(parts[1]):
                            named(parts[0])
        return tuple(sorted(found))

    def use(self, stack):
        """How the expression at the top of `stack` is used: 'deref', 'returned', 'tested', or ('local', hash) for a
        local it is stored in; 'deref' when no rule places it. stack: [(cursor, index of the child on the path)]."""
        api, unit = self.api, self.unit
        at = len(stack) - 1
        # Wrappers, and a branch of ?:, which is used as the ?: is.
        while at > 0 and (stack[at - 1][0].kind in (K_UNEXPOSED_EXPR, K_PAREN) or stack[at - 1][0].kind in K_CASTS
                          or stack[at - 1][0].kind == K_CONDITIONAL and stack[at - 1][1] > 0):
            at -= 1
        if at == 0:
            return 'deref'
        parent, index = stack[at - 1]
        kind = parent.kind
        if kind in (K_MEMBER_REF_EXPR, K_ARRAY_SUBSCRIPT) and index == 0:
            return 'deref'
        if kind == K_UNARY_OPERATOR:
            return 'tested' if api.unaryKind(parent) == U_LNOT else 'deref'
        if kind == K_RETURN:
            return 'returned'
        if kind == K_BINARY:
            op = api.binaryKind(parent)
            if op in (B_EQ, B_NE, B_LAND, B_LOR):
                return 'tested'
            if op == B_ASSIGN and index == 1:
                left = unit.bare(unit.children(parent)[0])
                if left.kind == K_DECL_REF_EXPR:
                    return ('local', api.hashCursor(api.referenced(left)))
            return 'deref'
        if kind in (K_IF_STMT, K_WHILE, K_FOR, K_CONDITIONAL) and index == 0 or kind == K_DO and index == 1:
            return 'tested'
        if kind == K_VAR:
            return ('local', api.hashCursor(parent))
        return 'deref'

    def note(self, subject, use, line, stack):
        if isinstance(use, tuple):
            self.locals[use[1]] = subject
            return
        if subject[0] == 'root':
            # checked: MR::isExistSceneObj(id) guards it, so the scene's holder is there too (getSceneObjHolder reads
            # the scene controller with no test).
            checked = self.guarded(subject, stack)
            self.roots.setdefault((subject[1], 'tested' if use == 'deref' and checked else use, checked), line)
            return
        if use == 'deref' and self.guarded(subject, stack):
            use = 'tested'
        self.calls.setdefault((subject[1], subject[2], use, self.guards(stack)), line)

    def go(self, node, stack):
        api, unit = self.api, self.unit
        for i, child in enumerate(unit.children(node)):
            stack.append((node, i))
            path = stack + [(child, -1)]
            if child.kind == K_CALL:
                subject = self.subject(child)
                if subject is not None and subject[0] == 'made':
                    # The holder must be there (createSceneObj reads it with no test); the object then is.
                    self.made.setdefault(subject[1], unit.line(child))
                    self.roots.setdefault((subject[1], 'tested', False), unit.line(child))
                elif subject is not None:
                    target = api.referenced(child)
                    if not (subject[0] == 'root' and unit.string(api.spelling(target)) == 'isExistSceneObj'):
                        self.note(subject, self.use(path), unit.line(child), path)
            elif child.kind == K_DECL_REF_EXPR:
                held = self.held(child)
                if held is not None:
                    self.note(held, self.use(path), unit.line(child), path)
            if child.kind != K_LAMBDA:
                self.go(child, stack)
            stack.pop()

# N-4002: which `const char *` parameters a function reads during the call only. Per row, per text parameter: where
# the function lets the address out of the call ("escape", its first place), and each callee parameter it hands the
# address to ("passes"); gen_types.py's prove_text_in closes these over the game. A use reads when it dereferences,
# compares or tests the address; a local copy, a pointer derived from it (p + n, ++p, &p[i], strchr's result) and a
# ?: branch are followed to their own uses; a call hands it on to the callee's parameter. Anything else lets it out: kept
# in a member, a global, a static local or an initializer list, returned, captured by a lambda, cast to a number, its
# address taken, or given to a call through a function pointer or past a C library variadic function's named parameters
# (TEXT_READERS names those that read them).
# A variadic function's `...` (one more entry, after the declared parameters) and a va_list parameter are proven the same
# way (TextUses.use_list): the va_list that va_start fills, and a va_list parameter, may be read by va_start, va_end and
# va_copy (a local copy is followed), read one value at a time by va_arg (a pointer is followed as a text is; a number
# is read; anything else lets it out) and handed to a callee's va_list parameter. A text given past a game variadic
# function's named parameters is handed to its `...`.
U_POST_INC, U_POST_DEC, U_PRE_INC, U_PRE_DEC, U_ADDR_OF = 1, 2, 3, 4, 5
B_ADD, B_SUB, B_COMMA = 6, 7, 33
B_READS = (10, 11, 12, 13, 14, 15, 16, 20, 21)  # <=>, <, >, <=, >=, ==, !=, &&, ||
T_CHARS = (4, 13)  # Char_U, Char_S: plain char
SC_NONE, SC_AUTO, SC_REGISTER = 1, 6, 7
# Every scalar a va_list may give (TextUses): bool, the character, integer and floating types; an enum. Its own name:
# T_NUMBERS above is the narrower set a parameter mark takes (markable), which this must not replace.
T_SCALARS = tuple(range(3, 24)) + (106,)
LIST_MARKERS = ('__builtin_va_start', '__builtin_va_end')  # read the list (va_start fills it, va_end ends it)
# C library functions whose result points into a text argument: (argument index), followed as the text is.
TEXT_DERIVED = {'strchr': 0, 'strrchr': 0, 'strstr': 0, 'strpbrk': 0}
# C library number readers (text, end, ...): the text is read when the end pointer given is null; any other end gets an
# address into the text, which is let out.
TEXT_NUMBERS = ('strtol', 'strtoul', 'strtoll', 'strtoull', 'strtof', 'strtod', 'strtold')
# Standard algorithms that call the function object they are given during the call only and keep no copy of it past
# their return: a lambda given straight to one is read as part of the function that writes it (TextUses.transient_lambda).
STD_CALLS_ONLY = ('find_if', 'find_if_not', 'any_of', 'all_of', 'none_of', 'count_if', 'for_each', 'remove_if',
                  'sort', 'stable_sort', 'lower_bound', 'upper_bound', 'equal_range', 'binary_search', 'partition',
                  'min_element', 'max_element')
# N-1093: the function pointers of the host's tables (nebula_game_api.h, luma_service_provider.h) whose every implementation
# only reads a text argument during the call, by "Struct::field" (gen_types.py TEXT_READERS gives each its indexes).
# Checked against the code: asset_find, asset_find_game and asset_added_child (host_main.cpp svc_asset_*) look the path up
# as a std::string_view; achievement (svc_achievement) finds and unlocks by std::string_view; movie_frame
# (RenderCore::attach_movie_frame) copies the name into its mark; copy_text copies the mod's text into the caller's buffer
# (luma_service_provider.h luma_text_in); report (LumaServices.cpp kernelReport, LumaLoader.cpp record) compares the place
# and the arguments and keeps its own copies (keepText, the mod log's entry); unknown_mod (kernelUnknownMod, sayCounted)
# hashes the place and logs it.
TEXT_FIELDS = ('NebulaHostServices::asset_find', 'NebulaHostServices::asset_find_game',
               'NebulaHostServices::asset_added_child', 'NebulaHostServices::achievement',
               'NebulaHostServices::movie_frame', 'LumaServiceKernel::copy_text', 'LumaServiceKernel::report',
               'LumaServiceKernel::unknown_mod')


class TextUses:
    """One row's walk for N-4002 (Unit.text_facts)."""

    def __init__(self, unit, function):
        self.unit, self.api, self.function = unit, unit.api, function
        self.params = {}  # a parameter's hash -> [(its cursor, index)]
        self.aliases = {}  # a local's hash -> [(its cursor, the text parameters' indexes it may hold)]

    def is_text(self, cxtype):
        api = self.api
        t = api.canonicalType(cxtype)
        if t.kind != T_POINTER:
            return False
        pointee = api.pointeeType(t)
        return api.canonicalType(pointee).kind in T_CHARS and bool(api.isConstType(pointee))

    def is_list(self, cxtype):
        return self.unit.type_text(cxtype) == 'va_list'

    def bare_type(self, cxtype):
        """A type's canonical spelling without its own const (a record's, written in front; a pointer's is after `*`, and
        a `const` in front of one is its pointee's)."""
        canonical = self.api.canonicalType(cxtype)
        text = self.unit.string(self.api.typeSpelling(canonical))
        if canonical.kind != T_POINTER and text.startswith('const '):
            return text[len('const '):]
        return text

    def list_local(self, cursor):
        """A non-static local va_list of this function (whatever the compiler's va_list type is)."""
        api = self.api
        if cursor.kind != K_VAR or not self.is_list(api.type(cursor)):
            return False
        if api.storageClass(cursor) not in (SC_NONE, SC_AUTO, SC_REGISTER) or api.tlsKind(cursor):
            return False
        return bool(api.equalCursors(api.semanticParent(cursor), self.function))

    def facts(self):
        """[None or {"escape": "line: why" or None, "passes": [[name, signature, index, line]]}] per parameter, a
        va_list parameter's with "list": "va_list"; a variadic function's has one more, its `...` ("list": "...")."""
        api = self.api
        count = max(api.numArgs(self.function), 0)
        self.dots = count if api.variadic(api.type(self.function)) else None
        texts = [None] * (count + (self.dots is not None))
        for i in range(count):
            p = api.argument(self.function, i)
            if self.is_text(api.type(p)):
                texts[i] = {'escape': None, 'passes': []}
                self.params.setdefault(api.hashCursor(p), []).append((p, i))
            elif self.is_list(api.type(p)):
                texts[i] = {'escape': None, 'passes': [], 'list': 'va_list'}
                self.params.setdefault(api.hashCursor(p), []).append((p, i))
        if self.dots is not None:
            texts[self.dots] = {'escape': None, 'passes': [], 'list': '...'}
        if all(t is None for t in texts):
            return texts
        # The locals that may hold a text parameter, to a fixed point (a copy made after its use in a loop), then the uses.
        while True:
            held = sum(len(ix) for bucket in self.aliases.values() for _, ix in bucket)
            self.texts = None
            self.walk(self.function, [], False)
            if sum(len(ix) for bucket in self.aliases.values() for _, ix in bucket) == held:
                break
        self.texts = texts
        self.walk(self.function, [], False)
        for t in texts:
            if t is not None:
                t['passes'] = sorted({tuple(p) for p in t['passes']}, key=lambda p: (p[3], p[0], p[1], p[2]))
                t['passes'] = [list(p) for p in t['passes']]
        return texts

    def held(self, ref):
        """The text parameters' indexes a reference names: a parameter's own, or those a local holds."""
        api = self.api
        target = api.referenced(ref)
        if api.isNull(target):
            return set()
        key = api.hashCursor(target)
        found = set()
        for c, i in self.params.get(key, []):
            if api.equalCursors(c, target):
                found.add(i)
        for c, ix in self.aliases.get(key, []):
            if api.equalCursors(c, target):
                found.update(ix)
        return found

    def hold(self, local, indexes):
        api = self.api
        bucket = self.aliases.setdefault(api.hashCursor(local), [])
        for c, ix in bucket:
            if api.equalCursors(c, local):
                ix.update(indexes)
                return
        bucket.append((local, set(indexes)))

    def walk(self, node, stack, in_lambda):
        unit = self.unit
        for i, child in enumerate(unit.children(node)):
            stack.append((node, i))
            if child.kind == K_CALL and self.dots is not None and self.api.numArgs(child) >= 1:
                # va_start(list, last): the local va_list holds the `...` from here.
                target = self.api.referenced(child)
                if not self.api.isNull(target) and unit.string(self.api.spelling(target)) == '__builtin_va_start':
                    list_ref = unit.bare(self.api.argument(child, 0))
                    local = self.api.referenced(list_ref) if list_ref.kind == K_DECL_REF_EXPR else None
                    if local is not None and not self.api.isNull(local) and self.list_local(local):
                        self.hold(local, {self.dots})
            if child.kind == K_DECL_REF_EXPR:
                indexes = self.held(child)
                if indexes:
                    self.note(indexes, self.use(stack + [(child, -1)], in_lambda), unit.line(child))
            self.walk(child, stack, in_lambda or child.kind == K_LAMBDA and not self.transient_lambda(stack))
            stack.pop()

    def transient_lambda(self, stack):
        """Whether the lambda just entered (stack's top child) is given straight to a standard algorithm that calls it
        during the call and keeps no copy (STD_CALLS_ONLY): its body is then read as part of this function's (N-1093)."""
        api, unit = self.api, self.unit
        at = len(stack) - 1
        while at >= 0 and (stack[at][0].kind in (K_UNEXPOSED_EXPR, K_PAREN) or stack[at][0].kind in K_CASTS):
            at -= 1
        if at < 0 or stack[at][0].kind != K_CALL:
            return False
        target = api.referenced(stack[at][0])
        if api.isNull(target) or target.kind not in FUNCTIONS:
            return False
        scope = unit.scope(target)
        names = [name for name, _, _ in scope] if scope is not None else []
        # std, or one of its inline namespaces (libc++'s __1, Android's __ndk1).
        return bool(names) and names[0] == 'std' and all(n.startswith('__') for n in names[1:]) and \
            unit.string(api.spelling(target)) in STD_CALLS_ONLY

    def note(self, indexes, use, line):
        if use[0] == 'alias':
            self.hold(use[1], indexes)
            return
        if self.texts is None or use[0] == 'read':
            return
        for i in indexes:
            t = self.texts[i]
            if use[0] == 'pass':
                t['passes'].append([use[1], use[2], use[3], line])
            elif t['escape'] is None:
                t['escape'] = f'{line}: {use[1]}'

    def local(self, cursor):
        """A non-static local variable or parameter of this function holding a pointer."""
        api = self.api
        if cursor.kind not in (K_VAR, K_PARM) or api.canonicalType(api.type(cursor)).kind != T_POINTER:
            return False
        if cursor.kind == K_VAR and (api.storageClass(cursor) not in (SC_NONE, SC_AUTO, SC_REGISTER) or api.tlsKind(cursor)):
            return False
        return bool(api.equalCursors(api.semanticParent(cursor), self.function))

    def use(self, path, in_lambda):
        """How the address at the top of `path` is used: ('read',), ('alias', local), ('pass', name, signature, index)
        or ('escape', why). path: [(cursor, index of the child on the path)]."""
        api, unit = self.api, self.unit
        if in_lambda:
            return ('escape', 'used in a lambda')
        if path[-1][0].kind == K_DECL_REF_EXPR and self.is_list(api.type(path[-1][0])):
            return self.use_list(path)
        at = len(path) - 1
        while True:
            if at == 0:
                return ('escape', 'used where no rule reads it')
            parent, index = path[at - 1]
            kind = parent.kind
            if kind in (K_UNEXPOSED_EXPR, K_PAREN) or kind in K_CASTS:
                t = api.canonicalType(api.type(parent)).kind
                if t == T_POINTER or kind == K_PAREN:
                    at -= 1
                    continue
                if t == T_BOOL:
                    return ('read',)
                return ('escape', 'converted to ' + unit.string(api.typeSpelling(api.type(parent))))
            if kind == K_CONDITIONAL:
                if index == 0:
                    return ('read',)
                at -= 1
                continue
            if kind == K_ARRAY_SUBSCRIPT or kind == K_UNARY_OPERATOR and api.unaryKind(parent) == U_DEREF:
                # A character read, or (under &) an address into the text.
                up = at - 1
                while up > 0 and path[up - 1][0].kind == K_PAREN:
                    up -= 1
                if up > 0 and path[up - 1][0].kind == K_UNARY_OPERATOR and api.unaryKind(path[up - 1][0]) == U_ADDR_OF:
                    at = up - 1
                    continue
                return ('read',)
            if kind == K_UNARY_OPERATOR:
                op = api.unaryKind(parent)
                if op == U_LNOT:
                    return ('read',)
                if op in (U_POST_INC, U_POST_DEC, U_PRE_INC, U_PRE_DEC):
                    at -= 1
                    continue
                return ('escape', 'its address taken' if op == U_ADDR_OF else 'used by an operator')
            if kind == K_BINARY:
                op = api.binaryKind(parent)
                if op in B_READS:
                    return ('read',)
                if op in (B_ADD, B_SUB):
                    if api.canonicalType(api.type(parent)).kind == T_POINTER:
                        at -= 1
                        continue
                    return ('read',)
                if op == B_COMMA:
                    if index == 0:
                        return ('read',)
                    at -= 1
                    continue
                if op == B_ASSIGN:
                    if index == 0:
                        return ('read',)  # the local itself given another address
                    left = unit.bare(unit.children(parent)[0])
                    target = api.referenced(left) if left.kind == K_DECL_REF_EXPR else None
                    if target is not None and not api.isNull(target) and self.local(target):
                        return ('alias', target)
                    return ('escape', 'stored')
                return ('escape', 'used by an operator')
            if kind == K_COMPOUND_ASSIGN:
                return ('read',)
            if kind in (K_IF_STMT, K_WHILE) and index == 0 or kind == K_DO and index == 1 or kind in (K_FOR, K_COMPOUND):
                return ('read',)
            if kind == K_VAR:
                if self.local(parent):
                    return ('alias', parent)
                return ('escape', 'kept in ' + unit.string(api.spelling(parent)))
            if kind == K_RETURN:
                return ('escape', 'returned')
            if kind == K_CALL:
                found = self.call(parent, path[at][0])
                if found == 'derived':
                    at -= 1
                    continue
                return found
            if kind == K_INIT_LIST:
                return ('escape', 'kept in an initializer list')
            if kind in FUNCTIONS:
                return ('escape', 'kept by a member initializer')
            return ('escape', 'used where no rule reads it')

    def use_list(self, path):
        """How a va_list that holds texts (the `...`, a va_list parameter) at the top of `path`, a reference to it, is
        used: ('read',), ('alias', local), ('pass', ...) or ('escape', why); see the rule's comment above."""
        api, unit = self.api, self.unit
        own = self.bare_type(api.type(path[-1][0]))
        at = len(path) - 1
        while True:
            if at == 0:
                return ('escape', 'a va_list used where no rule reads it')
            parent, index = path[at - 1]
            kind = parent.kind
            if kind == K_PAREN or (kind == K_UNEXPOSED_EXPR or kind in K_CASTS) and (
                    self.is_list(api.type(parent)) or self.bare_type(api.type(parent)) == own):
                # The list itself: as written, decayed to a pointer, or made const (a struct va_list about to be copied).
                at -= 1
                continue
            if kind == K_UNEXPOSED_EXPR and at == len(path) - 1 and not unit.string(api.spelling(parent)):
                # va_arg(list, T) (clang's VAArgExpr, whose operand is the list's name; a conversion of a name is
                # spelled with the name): one value read from the list.
                t = api.canonicalType(api.type(parent)).kind
                if t == T_POINTER:
                    return self.use(path[:at - 1] + [(parent, -1)], False)
                if t in T_SCALARS:
                    return ('read',)
                return ('escape', 'read from a va_list as ' + unit.string(api.typeSpelling(api.type(parent))))
            if kind == K_CALL:
                target = api.referenced(parent)
                spelling = '' if api.isNull(target) else unit.string(api.spelling(target))
                n = max(api.numArgs(parent), 0)
                j = next((j for j in range(n) if api.equalCursors(api.argument(parent, j), path[at][0])), None)
                if spelling in LIST_MARKERS and j == 0:
                    return ('read',)
                if spelling == '__builtin_va_copy' and j is not None:
                    if j == 0:
                        return ('read',)  # the copy's destination given a new list
                    dest = unit.bare(api.argument(parent, 0))
                    local = api.referenced(dest) if dest.kind == K_DECL_REF_EXPR else None
                    if local is not None and not api.isNull(local) and self.list_local(local):
                        return ('alias', local)
                    return ('escape', 'copied into a va_list that is not a local')
                if not api.isNull(target) and target.kind == K_CONSTRUCTOR and self.is_list(api.type(parent)):
                    at -= 1  # a copy of the list (a va_list that is a struct, given by value)
                    continue
                return self.call(parent, path[at][0])
            if kind == K_VAR:
                if self.list_local(parent):
                    return ('alias', parent)
                return ('escape', 'kept in ' + unit.string(api.spelling(parent)))
            if kind == K_RETURN:
                return ('escape', 'returned')
            return ('escape', 'a va_list used where no rule reads it')

    def span(self, cursor):
        """(file, start, end) where an expression is, as expanded; None when unknown."""
        api = self.api
        extent = api.extent(cursor)
        ends = []
        for location in (api.rangeStart(extent), api.rangeEnd(extent)):
            file, line, column, offset = c_void_p(), c_uint(), c_uint(), c_uint()
            api.expansion(location, byref(file), byref(line), byref(column), byref(offset))
            ends.append((file.value, offset.value))
        if ends[0][0] is None or ends[0][0] != ends[1][0]:
            return None
        return ends[0][0], ends[0][1], ends[1][1]

    @staticmethod
    def holds(outer, inner):
        return outer is not None and outer[0] == inner[0] and outer[1] <= inner[1] and inner[2] <= outer[2] and outer[1] < outer[2]

    def call(self, call, argument):
        """The use of `argument`, one of `call`'s arguments: ('pass', ...), 'derived' (the result points into it), or
        ('escape', why)."""
        api, unit = self.api, self.unit
        n = api.numArgs(call)
        j = next((j for j in range(max(n, 0)) if api.equalCursors(api.argument(call, j), argument)), None)
        if j is None:
            # The visit's cursor and the call's argument may be two nodes of one expression (a constructor's, an
            # overload's): the argument whose written place holds it, when exactly one does.
            at = self.span(argument)
            inside = [j for j in range(max(n, 0)) if at is not None and self.holds(self.span(api.argument(call, j)), at)]
            if len(inside) != 1:
                return ('escape', 'used by a call, not as an argument')
            j = inside[0]
        target = api.referenced(call)
        if not api.isNull(target) and target.kind == K_FIELD:
            # A host table's function pointer (host->asset_find(...)): read when TEXT_FIELDS names it.
            parent = api.semanticParent(target)
            field = '%s::%s' % (unit.string(api.spelling(parent)), unit.string(api.spelling(target)))
            if field in TEXT_FIELDS:
                return ('pass', field, '?', j)
        if api.isNull(target) or target.kind not in FUNCTIONS:
            return ('escape', 'given to a call through a function pointer')
        spelling = unit.string(api.spelling(target))
        if target.kind in (K_METHOD, K_CONVERSION) and spelling.startswith('operator') and not api.isStatic(target) \
                and n == api.numArgs(target) + 1:
            j -= 1  # a member operator's call: argument 0 is the object
            if j < 0:
                return ('escape', 'the object of a call')
        scope = unit.scope(target)
        library = scope is not None and [name for name, _, _ in scope] in ([], ['std'])
        if library and TEXT_DERIVED.get(spelling) == j:
            return 'derived'
        if library and spelling in TEXT_NUMBERS and j == 0:
            end = unit.bare(api.argument(call, 1)) if n >= 2 else None
            # Null as written (nullptr, NULL, 0): a macro's or a variable's value is not read here.
            null = end is not None and (unit.text_of(end) or b'').strip() in (b'nullptr', b'NULL', b'0')
            if not null:
                return ('escape', f'given to {spelling} with an end pointer')
            return ('pass', spelling, '?', 0)
        # The C library's own (a system header's) is read by its name (TEXT_READERS), also where the header defines it
        # inline (Android's fortified strcpy, snprintf), which would otherwise be read as a function of this file.
        ident = None if library and api.inSystem(api.location(target)) else unit.text_identity(target)
        if j >= max(api.numArgs(target), 0):
            # Past the named parameters: a C library formatter's (gen_types.py's TEXT_READERS), or a game variadic
            # function's `...`, its entry after the declared parameters (TextUses.facts).
            if ident is not None and api.variadic(api.type(target)):
                unit.text_calls.append(target)
                return ('pass', ident[0], ident[1], max(api.numArgs(target), 0))
            if library:
                return ('pass', spelling, '...', j)
            return ('escape', f'given to {spelling}\'s ...')
        if ident is None:
            if library:
                return ('pass', spelling, '?', j)
            return ('escape', f'given to {spelling}, which no row names')
        unit.text_calls.append(target)
        return ('pass', ident[0], ident[1], j)


def number_value(written, floating):
    """A number as C++ writes it, read: None for a form this does not read."""
    text = written.replace("'", '')
    try:
        if floating:
            text = text.rstrip('fFlL')
            return float.fromhex(text) if text.lower().startswith('0x') else float(text)
        text = text.rstrip('uUlLzZ')
        low = text.lower()
        if low.startswith('0x'):
            return int(text[2:], 16)
        if low.startswith('0b'):
            return int(text[2:], 2)
        if len(text) > 1 and text.startswith('0'):
            return int(text[1:], 8)
        return int(text, 10)
    except ValueError:
        return None


def number_kind(type_kind, size):
    """luma::Number's kind (luma_hook.h): 1 f32, 2 f64, 3 s8, 4 u8, 5 s16, 6 u16, 7 s32, 8 u32, 9 s64, 10 u64 (11 bool:
    a file's constant only, constant_key); None
    for any other type."""
    if type_kind == 21 and size == 4:
        return 1
    if type_kind == 22 and size == 8:
        return 2
    sizes = {1: 0, 2: 2, 4: 4, 8: 6}
    if size not in sizes:
        return None
    if type_kind in T_SIGNED:
        return 3 + sizes[size]
    if type_kind in T_UNSIGNED:
        return 4 + sizes[size]
    return None


def mark_text(entry):
    """A mark entry as its macros are written, for a refusal."""
    text = 'LUMA_' + entry['way'].upper()
    if entry['count'] is not None:
        text += f' LUMA_COUNT(parameter {entry["count"] + 1})'
    if entry['fixed'] is not None:
        text += f' LUMA_COUNT_FIXED({entry["fixed"]})'
    return text + (' LUMA_NULLABLE' if entry['nullable'] else '')


def qualified_call(scope):
    """What goes before a free function's name to call it from its own body. Inside an unnamed namespace: nothing,
    since a qualified name would look in the named namespace around it first."""
    names = [name for name, _, _ in scope]
    if not all(names):
        return ''
    return '::' + ''.join(name + '::' for name in names)


def quote(text):
    return '"' + text.replace('\\', '\\\\').replace('"', '\\"') + '"'


WRITTEN = None  # a dict while the cache wants to know what this run writes: path -> bytes


def write_if_changed(path, data):
    if WRITTEN is not None:
        WRITTEN[str(path)] = data
    path = pathlib.Path(path)
    if path.exists() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def write_depfile(path, output, included):
    """What OUTPUT was made from, as a Makefile rule (Ninja reads it)."""

    def escape(name):
        return name.replace('\\', '/').replace(' ', '\\ ')

    names = sorted({escape(name) for name in included if name})
    write_if_changed(path, (escape(output) + ': ' + ' \\\n  '.join(names) + '\n').encode())


def listed_entry(text, output):
    """OUTPUT's entry read from the list's text alone, when it is written as CMake writes it (an object that begins on
    its own line, "file" by its full path); else None, and the whole list is read. The game's list is 9 MB, read by
    every run: 65 ms whole, 5 ms this way."""
    at = text.find('"file": ' + json.dumps(os.path.abspath(output)))
    start = text.rfind('\n{', 0, at) if at >= 0 else -1
    if start < 0:
        return None
    try:
        entry, end = json.JSONDecoder().raw_decode(text, start + 1)
    except ValueError:
        return None
    return entry if end > at else None


def command_for(commands, output):
    wanted = os.path.normcase(os.path.abspath(output))
    text = pathlib.Path(commands).read_text(encoding='utf-8')
    one = listed_entry(text, output)
    for entry in [one] if one else json.loads(text):
        file = entry['file']
        if not os.path.isabs(file):
            file = os.path.join(entry['directory'], file)
        if os.path.normcase(os.path.abspath(file)) == wanted:
            return entry.get('arguments') or split_command(entry['command']), entry['directory']
    sys.exit(f'instrument.py: {commands} has no command for {output}')


def split_command(command):
    """A command line as its program would receive it."""
    if os.name != 'nt':
        return shlex.split(command)
    count = c_int()
    split = ctypes.windll.shell32.CommandLineToArgvW
    split.restype, split.argtypes = POINTER(ctypes.c_wchar_p), [ctypes.c_wchar_p, POINTER(c_int)]
    argv = split(command, byref(count))
    return [argv[i] for i in range(count.value)]


# The speed profile's flags: they shape the code, so no parse is given them and no profile file can change a result.
PROFILE_FLAGS = ('-fprofile-instr-use', '-fprofile-use', '-fno-profile-instr-use')
# What a command says that changes no parse beyond the names the compiler predefines, which the entries hold
# (predefines): the CPU level, LTO, warnings (parse_arguments turns them all off).
CODE_FLAGS = ('-march=', '-mtune=', '-mcpu=', '-flto', '-fno-lto', '-fsplit-lto-unit', '-fno-split-lto-unit')
# The names a header can ask the compiler about: the reserved ones, as every predefined feature macro is.
RESERVED_NAME = re.compile(rb'(?<![\w$])_[_A-Z]\w*')


def command_words(args):
    """A parse's arguments as the cache's key has them: without the ones that only shape machine code."""
    return [a for a in args if not a.startswith(CODE_FLAGS) and not (a.startswith('-W') and not a.startswith(('-Wp,', '-Wa,', '-Wl,')))]


def predefines(args, directory, cache):
    """{name: value} of what the compiler of a compile command predefines under its flags, asked of the compiler once
    for each set of flags and kept in the cache folder."""
    asked, skip = [args[0]], False
    for a in args[1:]:
        if skip:
            skip = False
        elif a in ('-include', '-imacros', '-I', '-iquote', '-isystem', '-idirafter'):
            skip = True
        elif not a.startswith(('-include', '-imacros', '-I', '-iquote', '-isystem', '-idirafter', '-o')) and a != '-c':
            asked.append(a)
    stamp = os.stat(args[0]) if os.path.isfile(args[0]) else None
    stands = asked + (['%d %d' % (stamp.st_size, stamp.st_mtime_ns)] if stamp else [])
    kept = pathlib.Path(cache) / 'predefines' / (hashlib.sha256('\0'.join(stands).encode('utf-8', 'surrogateescape')).hexdigest() + '.defs')
    try:
        body = unsealed(kept.read_bytes())
        if body is not None:
            return json.loads(body)
    except (OSError, ValueError):
        pass
    said = subprocess.run(asked + ['-dM', '-E', '-x', 'c' if any(a.startswith(('-std=c1', '-std=gnu1', '-std=c9', '-std=gnu9'))
                                                                 and '++' not in a for a in asked) else 'c++', '-'],
                          cwd=directory, stdin=subprocess.DEVNULL, capture_output=True)
    if said.returncode:
        raise OSError('the compiler does not say what it predefines: ' + said.stderr.decode('utf-8', 'replace')[-500:])
    found = {}
    for line in said.stdout.decode('utf-8', 'replace').splitlines():
        words = line.split(None, 2)
        if len(words) >= 2 and words[0] == '#define':
            name, bracket, rest = words[1].partition('(')
            found[name] = bracket + rest + ' ' + words[2] if len(words) == 3 else bracket + rest
    kept.parent.mkdir(parents=True, exist_ok=True)
    part = kept.with_name('%d.part' % os.getpid())
    part.write_bytes(sealed(json.dumps(found).encode('utf-8')))
    try:
        os.replace(part, kept)
    except OSError:  # another run is putting or reading it
        part.unlink(missing_ok=True)
    return found


def parse_arguments(args, source):
    """The compile command's arguments for a parse of `source`: no output, no dependency file, no input of its own, no
    speed profile."""
    kept = [args[0]]
    skip = 0
    for a in args[1:]:
        if skip:
            skip -= 1
        elif a in ('-o', '-MF', '-MT', '-MQ'):
            skip = 1
        elif a in ('-c', '-MD', '-MMD', '-MP') or a.startswith('-o') and a.endswith(('.obj', '.o')):
            pass
        elif not a.startswith('-') and a.endswith(('.cpp', '.cc', '.c')) or a.split('=')[0] in PROFILE_FLAGS:
            pass
        else:
            kept.append(a)
    return kept + ['-fsyntax-only', '-Wno-everything', str(source)]


# ---- the cache of this tool's results by content (NEBULA_LUMA_CACHE)
#
# KEY folder: NEBULA_LUMA_CACHE/ab/abcd.../, the hash of what is known before a parse: SOURCE's text and path, its
# command, the two tools' text, libclang's size and date. In it any number of entries, one for each set of headers seen:
# the files the parse read, each with its hash (a file of the tree or of the build folder) or its size and date (the
# compiler's and the system's), what it wrote, and which of the names it could have included exist in which folders (a
# header that was not there when the entry was made and now stands earlier on the search path, or answers a
# __has_include, changes that). The paths of the tree and of the build folder are kept as words, so every worktree and
# build folder takes the same entry.
CACHE_LIMIT = 4 << 30          # bytes; beyond it the entries longest unused go
CACHE_TRIM_EVERY = 3600        # seconds between two looks at the size
SEARCH_FLAGS = ('-I', '-iquote', '-isystem', '-idirafter', '-imsvc', '/I', '-external:I', '/external:I')
SEARCH_ENVIRONMENT = ('INCLUDE', 'CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'VCINSTALLDIR', 'VCTOOLSINSTALLDIR',
                      'WINDOWSSDKDIR', 'WINDOWSSDKVERSION', 'UNIVERSALCRTSDKDIR', 'UCRTVERSION', 'SDKROOT')
INCLUDED_NAME = re.compile(rb'(?:#[ \t]*(?:include|include_next|import)[ \t]*|__has_include(?:_next)?[ \t]*\([ \t]*)'
                           rb'[<"]([^<>"\r\n]+)[>"]')
WORD = re.compile(rb'\x01([01])\.([012])\x01')


class Places:
    """The tree's and the build folder's paths, to words and back, in each way a path is spelled in a file."""

    def __init__(self, tree, build):
        self.roots = [os.path.abspath(tree), os.path.abspath(build)]
        self.spellings = []  # by root: forward slashes, backslashes, backslashes doubled (in a JSON or C string)
        for root in self.roots:
            forward = root.replace('\\', '/').rstrip('/')
            self.spellings.append([forward.encode(), forward.replace('/', '\\').encode(),
                                   forward.replace('/', '\\\\').encode()])
        found = {}
        for r, spellings in enumerate(self.spellings):
            for s, spelling in enumerate(spellings):
                found.setdefault(spelling, b'\x01%d.%d\x01' % (r, s))
        self.words = found
        # The longer first (a build folder inside the tree), and only a whole folder's name (not tree-2 for tree).
        self.pattern = re.compile(b'(?:%s)(?![\\w.~-])' % b'|'.join(re.escape(k) for k in sorted(found, key=len, reverse=True)))

    def to_words(self, data):
        return self.pattern.sub(lambda m: self.words[m.group(0)], data)

    def from_words(self, data):
        return WORD.sub(lambda m: self.spellings[int(m.group(1))][int(m.group(2))], data)

    def word(self, text):
        return self.to_words(text.encode('utf-8')).decode('utf-8')

    def path(self, text):
        return self.from_words(text.encode('utf-8')).decode('utf-8')

    def left_in(self, data):
        """Whether a root's path still stands in data in some spelling these words do not cover (another case)."""
        plain = data.lower().replace(b'\\', b'/').replace(b'//', b'/')
        return any(spellings[0].lower().replace(b'//', b'/') in plain for spellings in self.spellings)


ENTRY_MARK = b'luma-entry 1\n'


def sealed(body):
    """An entry's bytes: its mark, the body's size and hash, the body."""
    return ENTRY_MARK + len(body).to_bytes(8, 'little') + hashlib.sha256(body).digest() + body


def unsealed(data):
    """The body of an entry that is whole: as long as it says, with the hash it says; else None. A machine that stops
    in the middle leaves a file cut short, or one of its full length with zeros where nothing reached the disk."""
    head = len(ENTRY_MARK) + 40
    size = int.from_bytes(data[len(ENTRY_MARK):head - 32], 'little')
    if not data.startswith(ENTRY_MARK) or len(data) != head + size:
        return None
    body = data[head:head + size]
    return body if hashlib.sha256(body).digest() == data[head - 32:head] else None


def file_hash(path):
    with open(path, 'rb') as f:
        return hashlib.sha256(f.read()).hexdigest()


def names_there(folders, names):
    """Which of the include names exist in which of the folders, as "folder|name"."""
    by_parent = {}
    for name in names:
        parent, _, base = name.rpartition('/')
        by_parent.setdefault(parent, set()).add(base.lower())
    there = []
    for i, folder in enumerate(folders):
        for parent, bases in by_parent.items():
            try:
                with os.scandir(os.path.join(folder, parent) if parent else folder) as listing:
                    have = {e.name.lower() for e in listing}
            except OSError:
                continue
            there.extend(f'{i}|{parent}|{base}' for base in bases & have)
    return sorted(there)


class Cache:
    def __init__(self, folder, source, args, directory, libclang, build):
        self.started = time.time_ns()
        self.root = pathlib.Path(folder)
        self.args, self.directory = args, directory
        tool = pathlib.Path(__file__).resolve()
        self.places = Places(tool.parents[2], build)
        stamp = os.stat(libclang)
        self.defined = predefines(args[:args.index('-fsyntax-only')] if '-fsyntax-only' in args else args, directory, folder)
        stands = ['luma cache 2', '%d.%d' % sys.version_info[:2], file_hash(tool), file_hash(tool.parent / 'gen_types.py'),
                  '%d %d' % (stamp.st_size, stamp.st_mtime_ns), file_hash(source), self.places.word(directory)]
        stands += [self.places.word(a) for a in command_words(args)]
        environment = {k.upper(): v for k, v in os.environ.items()}
        stands += [self.places.word(f'{k}={environment[k]}') for k in SEARCH_ENVIRONMENT if k in environment]
        key = hashlib.sha256('\0'.join(stands).encode('utf-8', 'surrogateescape')).hexdigest()
        self.folder = self.root / key[:2] / key

    def take(self, output, depfile):
        """Writes what an entry that still holds says, and True; False when there is none. A damaged one is none."""
        try:
            entries = sorted(self.folder.glob('*.entry'), key=lambda p: p.stat().st_mtime_ns, reverse=True)
        except OSError:
            return False
        for entry in entries:
            try:
                sound = unsealed(entry.read_bytes())
                if sound is None:
                    continue
                body = zlib.decompress(sound)
                head_end = body.index(b'\n')
                head = json.loads(body[:head_end])
                if not self.holds(head):
                    continue
                at, outputs = head_end + 1, []
                for suffix, size in head['outputs']:
                    outputs.append((output + suffix, self.places.from_words(body[at:at + size])))
                    at += size
                included = [self.places.path(name) for name, *_ in head['files']]
            except (OSError, ValueError, KeyError, TypeError, IndexError, zlib.error):
                continue
            for path, content in outputs:
                write_if_changed(path, content)
            if depfile:
                write_depfile(depfile, output, included)
            try:
                os.utime(entry)  # used now: the last to go
            except OSError:
                pass
            return True
        return False

    def holds(self, head):
        for name, *stands in head['files']:
            path = os.path.join(self.directory, self.places.path(name))
            if len(stands) == 1:
                if file_hash(path) != stands[0]:
                    return False
            else:
                stamp = os.stat(path)
                if [stamp.st_size, stamp.st_mtime_ns] != stands:
                    return False
        if {n: self.defined[n] for n in head['reserved'] if n in self.defined} != head['defined']:
            return False
        return names_there([self.places.path(f) for f in head['folders']], head['names']) == head['there']

    def searched(self):
        """(the folders the command names, the headers it forces in)"""
        folders, forced = [], []
        for i, word in enumerate(self.args):
            if word == '-include' and i + 1 < len(self.args):
                forced.append(self.args[i + 1])
            for flag in SEARCH_FLAGS:
                if word == flag and i + 1 < len(self.args):
                    folders.append(self.args[i + 1])
                elif word.startswith(flag) and len(word) > len(flag):
                    folders.append(word[len(flag):])
        return [os.path.join(self.directory, f) for f in folders], forced

    def keep(self, output, included, written):
        """Keeps what this run wrote. Nothing is kept that a later run could not be sure of: a file changed since this
        run began, or a path of the tree or the build folder that the words do not cover."""
        folders, names = self.searched()
        files, reserved = [], set()
        for name in sorted(set(filter(None, included))):
            path = os.path.join(self.directory, name)
            word = self.places.word(name)
            stamp = os.stat(path)
            parts = name.replace('\\', '/').split('/')
            names += [parts[-1], '/'.join(parts[-2:])]
            content = pathlib.Path(path).read_bytes()
            reserved.update(RESERVED_NAME.findall(content))
            if word == name and os.path.isabs(name):
                files.append([word, stamp.st_size, stamp.st_mtime_ns])
                continue
            if stamp.st_mtime_ns >= self.started:
                return
            files.append([word, hashlib.sha256(content).hexdigest()])
            names += [n.decode('utf-8', 'replace') for n in INCLUDED_NAME.findall(content)]
            folders.append(os.path.dirname(path))
        names = sorted({n.replace('\\', '/') for n in names if not os.path.isabs(n)})
        folders = list(dict.fromkeys(os.path.normpath(f) for f in folders))
        outputs, blobs = [], []
        for path, content in written.items():
            if not path.startswith(output) or WORD.search(content):
                return
            blob = self.places.to_words(content)
            if self.places.left_in(blob):
                return
            outputs.append([path[len(output):], len(blob)])
            blobs.append(blob)
        reserved.update(RESERVED_NAME.findall('\0'.join(command_words(self.args)).encode('utf-8', 'replace')))
        reserved = sorted(n.decode('ascii', 'replace') for n in reserved)
        head = {'reserved': reserved, 'defined': {n: self.defined[n] for n in reserved if n in self.defined}, 'files': files, 'folders': [self.places.word(f) for f in folders], 'names': names,
                'there': names_there(folders, names), 'outputs': outputs}
        data = sealed(zlib.compress(json.dumps(head).encode('utf-8') + b'\n' + b''.join(blobs), 1))
        self.folder.mkdir(parents=True, exist_ok=True)
        # Under another name, on the disk, then renamed: no stop leaves a half-written file under an entry's name.
        part = self.folder / f'{os.getpid()}.part'
        with open(part, 'wb') as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        try:
            os.replace(part, self.folder / (hashlib.sha256(data).hexdigest()[:32] + '.entry'))
        except OSError:  # another run is putting or reading the same entry
            part.unlink(missing_ok=True)
        trim_cache(self.root, CACHE_LIMIT)


def trim_cache(root, limit):
    """At most once an hour: entries longest unused go until the folder is under nine tenths of the limit."""
    mark = root / 'trimmed'
    try:
        if time.time() - mark.stat().st_mtime < CACHE_TRIM_EVERY:
            return
    except OSError:
        pass
    mark.write_bytes(b'')  # first: the runs beside this one see it and leave the work to this one
    found, total = [], 0
    for at, _, files in os.walk(root):
        for name in files:
            if name.endswith(('.entry', '.defs', '.part')):
                path = os.path.join(at, name)
                try:
                    stamp = os.stat(path)
                except OSError:
                    continue
                found.append((stamp.st_mtime_ns, stamp.st_size, path))
                total += stamp.st_size
    if total <= limit:
        return
    for _, size, path in sorted(found):
        try:
            os.remove(path)
        except OSError:
            continue
        total -= size
        try:
            os.rmdir(os.path.dirname(path))  # only when it is empty now
        except OSError:
            pass
        if total <= limit * 9 // 10:
            return


def check_libclang(argv):
    compiler = argv[argv.index('--compiler') + 1] if '--compiler' in argv else None
    named = argv[argv.index('--libclang') + 1] if '--libclang' in argv else None
    if not compiler and not named:
        sys.exit(__doc__)
    path = find_libclang(named, compiler)
    try:
        lib = ctypes.CDLL(path)
    except OSError as error:
        sys.exit(f'instrument.py: {path} does not load: {error}')
    old = too_old(path, lib)
    if old:
        sys.exit(old)
    print(f'row generator libclang: {path}, {libclang_version(lib)}')


def main():
    # A self-test that starts this tool as a child process runs it under the live-state guard (tools/gate/selftest_guard.py).
    global WRITTEN
    import pathlib as _pathlib
    import sys as _sys
    _gate = str(_pathlib.Path(__file__).resolve().parents[1] / "gate")
    _sys.path.insert(0, _gate)
    try:
        import selftest_guard
    finally:
        _sys.path.remove(_gate)
    selftest_guard.install_if_asked()
    argv = sys.argv[1:]
    if '--check-libclang' in argv:
        return check_libclang(argv)
    options = {}
    for flag in ('--commands', '--root', '--libclang', '--entry', '--depfile'):
        if flag in argv:
            at = argv.index(flag)
            options[flag] = argv[at + 1]
            del argv[at:at + 2]
    if len(argv) != 2 or '--commands' not in options:
        sys.exit(__doc__)
    source, output = (os.path.abspath(a) for a in argv)
    root = os.path.abspath(options.get('--root', os.path.dirname(source)))
    commands = os.path.abspath(options['--commands'])
    args, directory = command_for(commands, options.get('--entry', output))
    args = parse_arguments(args, pathlib.Path(source).resolve())
    libclang = find_libclang(options.get('--libclang'), args[0])
    resource_dir = own_resource_dir(libclang, args[0])
    if resource_dir is not None and '-resource-dir' not in args:
        args = args[:1] + ['-resource-dir', resource_dir] + args[1:]
    cache = None
    if os.environ.get('NEBULA_LUMA_CACHE'):
        try:
            cache = Cache(os.environ['NEBULA_LUMA_CACHE'], source, args + ['--root', root], directory, libclang,
                          os.path.dirname(commands))
            if cache.take(output, options.get('--depfile')):
                return
            WRITTEN = {}
        except OSError as error:  # a cache that cannot be used costs a parse, never the build
            print(f'instrument.py: the cache is not used: {error}')
            cache = None
    import gen_types  # the type rows' reader; it imports this module (see the end of this file)
    gen_types.set_target(args)
    api = gen_types.Api(libclang)
    os.chdir(directory)
    index = api.createIndex(0, 0)
    tu = c_void_p()
    encoded = (c_char_p * len(args))(*[a.encode() for a in args])
    code = api.parse(index, None, encoded, len(args), None, 0, PARSE_OPTIONS, byref(tu))
    if code != 0 or not tu:
        sys.exit(f'instrument.py: {source} could not be parsed (libclang error {code})')
    errors = []
    for i in range(api.numDiagnostics(tu)):
        diagnostic = api.diagnostic(tu, i)
        if api.severity(diagnostic) >= 3:
            cx = api.formatDiagnostic(diagnostic, 0x1 | 0x2)
            errors.append((api.cstring(cx) or b'').decode('utf-8', 'replace'))
    if errors:
        sys.exit(f'instrument.py: {source} does not compile:\n' + '\n'.join(errors[:20]))
    unit = Unit(api, tu, source, root)
    unit.walk(api.cursor(tu))
    types = gen_types.Reader(api, tu, [], unit_pass=True, unit=unit)
    types.walk(api.cursor(tu))
    unit.type_rows(types)
    unit.read_marks()
    unit.function_facts(types)
    unit.places(types)
    unit.needs_facts()
    unit.write(output)
    written, WRITTEN = WRITTEN, None
    included = []
    if cache or '--depfile' in options:
        def note(file, _stack, _depth, _data):
            included.append(unit.string(api.fileName(file)))

        api.inclusions(tu, INCLUSION(note), None)
    if '--depfile' in options:
        write_depfile(options['--depfile'], output, included)
    if cache:
        try:
            cache.keep(output, included, written)
        except OSError as error:
            print(f'instrument.py: the result of {source} is not kept: {error}')


if __name__ == '__main__':
    # As the module gen_types imports, so both use one set of ctypes structures.
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import instrument
    instrument.main()
