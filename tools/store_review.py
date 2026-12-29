#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["libclang==18.1.1", "pillow==12.0.0"]
# ///
"""Checks an effect somebody sent before its author's code is trusted with
anything: first the text, then the syntax tree, then the machine code, and only
then it runs - on this computer, under sanitizers, in a sandbox.

  uv run tools/store_review.py store/community/Name.cpp

Writes out/review/<Name>/: report.md, sheet.png, sheet-back.png (the lamp turned
half round) and sheet.webp. Exit status 1 when the effect cannot be taken.

What may be used is a list, not a list of what may not: store/community-api.txt
for functions and types, KINDS and MACROS below for the language itself. What
this check cannot see is written in docs/store-authors.md - the owner reads the
code of every effect anyway, and the report says where to look.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from collections import defaultdict
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parent))
import module  # noqa: E402
import store  # noqa: E402

ROOT = store.ROOT
API = ROOT / "store/community-api.txt"
WORK = store.WORK / "review"
OUT = ROOT / "out/review"

MAX_SOURCE = 64 * 1024
MAX_IMAGE, BIG_IMAGE = 16 * 1024, 8 * 1024
MAX_STACK = 512       # bytes in one function; render() runs on the lamp's 4 KB stack
STROBE = 0.03         # docs in tools/preview.py; the built-in effects are below 0.001
COST_MS, COST_MS_MAX = 2.5, 5.0

INCLUDES = {"<FastLED.h>", "<algorithm>", "<stdint.h>", "<stddef.h>"} | {f'"core/{h}.h"' for h in (
    "Curve", "Cylinder", "Draw", "Effect", "Env", "Fixed", "Flash", "Font", "Frame", "FrameOps", "Noise", "Osc",
    "Palettes", "Param", "Registry", "Trig")}

# The names that are macros in the lamp's build. Anything else that is one there
# (WRITE_PERI_REG, GPOS) could look like the author's own function here.
MACROS = {"PARAM", "FSTR", "REGISTER_EFFECT", "CORE_PROGMEM", "CORE_READ_BYTE", "FL_PROGMEM", "MATRIX_WIDTH", "MATRIX_HEIGHT",
          "MATRIX_WRAP_X", "INT8_MIN", "INT8_MAX", "UINT8_MAX", "INT16_MIN", "INT16_MAX", "UINT16_MAX", "INT32_MIN",
          "INT32_MAX", "UINT32_MAX"}

WORDS = {
    "asm": "ассемблер", "goto": "goto", "new": "выделение памяти", "delete": "освобождение памяти",
    "union": "union (подмена типа)", "extern": "extern", "volatile": "volatile", "template": "шаблоны",
    "decltype": "decltype", "reinterpret_cast": "reinterpret_cast", "const_cast": "const_cast",
    "dynamic_cast": "dynamic_cast", "typeid": "typeid", "throw": "исключения", "try": "исключения",
    "catch": "исключения", "thread_local": "thread_local", "friend": "friend", "alignas": "alignas",
    "register": "register",
}
ATTRIBUTES = {"nodiscard", "maybe_unused", "fallthrough"}

# What the built-in effects are written with, plus a few harmless relatives.
KINDS = set("""
ARRAY_SUBSCRIPT_EXPR BINARY_OPERATOR BREAK_STMT CALL_EXPR CASE_STMT CHARACTER_LITERAL CLASS_DECL
COMPOUND_ASSIGNMENT_OPERATOR COMPOUND_STMT CONDITIONAL_OPERATOR CONSTRUCTOR CONTINUE_STMT CSTYLE_CAST_EXPR
CXX_ACCESS_SPEC_DECL CXX_BASE_SPECIFIER CXX_BOOL_LITERAL_EXPR CXX_FINAL_ATTR CXX_FOR_RANGE_STMT
CXX_FUNCTIONAL_CAST_EXPR CXX_METHOD CXX_NULL_PTR_LITERAL_EXPR CXX_OVERRIDE_ATTR CXX_REINTERPRET_CAST_EXPR
CXX_STATIC_CAST_EXPR CXX_THIS_EXPR CXX_UNARY_EXPR DECL_REF_EXPR DECL_STMT DEFAULT_STMT DO_STMT ENUM_CONSTANT_DECL
ENUM_DECL FIELD_DECL FLOATING_LITERAL FOR_STMT FUNCTION_DECL IF_STMT INIT_LIST_EXPR INTEGER_LITERAL LAMBDA_EXPR
MEMBER_REF MEMBER_REF_EXPR NAMESPACE NAMESPACE_REF NULL_STMT OVERLOADED_DECL_REF PAREN_EXPR PARM_DECL RETURN_STMT
STATIC_ASSERT STRING_LITERAL STRUCT_DECL SWITCH_STMT TEMPLATE_REF TYPEDEF_DECL TYPE_ALIAS_DECL TYPE_REF UNARY_OPERATOR
UNEXPOSED_ATTR UNEXPOSED_EXPR USING_DECLARATION VARIABLE_REF VAR_DECL WARN_UNUSED_RESULT_ATTR WHILE_STMT
""".split())

SPECIAL = re.compile(r"\t(wsr|rsr|xsr|wur|rur|rsil|waiti|rf[a-z]+|syscall|simcall|break|wer|rer|l32e|s32e)\b")


class Findings:
    def __init__(self):
        self.errors, self.notes, self.facts = [], [], []

    def error(self, text, line=None):
        self._add(self.errors, text, line)

    def note(self, text, line=None):
        self._add(self.notes, text, line)

    @staticmethod
    def _add(where, text, line):
        text = f"строка {line}: {text}" if line else text
        if text not in where:
            where.append(text)


# ------------------------------------------------------------------- the text
def blank(text, f):
    """The code with comments and the insides of literals turned into spaces,
    every offset kept. A small lexer of its own: a regular expression is easy to
    fool about where a comment or a string begins."""
    out, i, n = list(text), 0, len(text)

    def wipe(a, b):
        for k in range(a, b):
            if out[k] != "\n":
                out[k] = " "

    def line(at):
        return text.count("\n", 0, at) + 1

    while i < n:
        c = text[i]
        if text.startswith("//", i):
            end = text.find("\n", i)
            end = n if end < 0 else end
            wipe(i, end)
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end < 0:
                f.error("комментарий не закрыт", line(i))
            end = n if end < 0 else end + 2
            wipe(i, end)
        elif c in "\"'":
            # R"(...)", u8"...", 1'000: spelled so, the end of the literal is
            # somewhere else than it looks.
            if i and (text[i - 1].isalnum() or text[i - 1] == "_"):
                f.error(f"перед {c} не должно быть буквы или цифры (сырые строки, приставки, 1'000)", line(i))
            end = i + 1
            while end < n and text[end] != c and text[end] != "\n":
                end += 2 if text[end] == "\\" else 1
            if end >= n or text[end] != c:
                f.error("литерал не закрыт на своей строке", line(i))
            wipe(i + 1, min(end, n))
            end += 1
        else:
            end = i + 1
        i = end
    return "".join(out)


def check_text(path, f):
    """Everything that must be settled before a compiler sees the file: an
    #include alone could already print somebody's file into a public log."""
    if not re.fullmatch(r"[A-Z][A-Za-z0-9]{1,30}\.cpp", path.name):
        f.error("имя файла — латиницей с заглавной буквы, вида MyEffect.cpp")
    raw = path.read_bytes()
    if path.is_symlink() or not path.is_file():
        f.error("это не обычный файл")
    if len(raw) > MAX_SOURCE:
        f.error(f"исходник {len(raw)} байт, больше {MAX_SOURCE}")
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        f.error("файл не в UTF-8")
        return ""
    for n, line in enumerate(text.split("\n"), 1):
        if re.search(r"[\x00-\x08\x0b-\x1f\x7f-\x9f]", line):
            f.error("управляющие знаки (или концы строк Windows)", n)
        if re.search(r"[\u00ad\u061c\u200b-\u200f\u2028-\u202e\u2060-\u206f\ufeff]", line):
            f.error("невидимые знаки: код может выглядеть не так, как работает", n)
        if line.rstrip().endswith("\\"):
            f.error("обратная черта в конце строки", n)
    code = blank(text, f)
    lines = text.split("\n")
    for n, line in enumerate(code.split("\n"), 1):
        if re.search(r"[^\x00-\x7f]", line):
            f.error("в коде (не в строке и не в комментарии) не латинская буква", n)
        if "\\" in line or "??" in line:  # ??/ is a backslash to some compilers
            f.error("обратная черта в коде", n)
        if re.match(r"\s*(#|%:)", line):
            m = re.fullmatch(r'#include +(<[^>"]+>|"[^"<>]+")\s*(//.*)?', lines[n - 1])
            if not m:
                f.error("из директив разрешён только #include", n)
            elif m[1] not in INCLUDES:
                f.error(f"#include {m[1]} не из списка: нужны заголовки core/ и FastLED", n)
        elif "#" in line or re.search(r"%:|<%|%>|<:|:>", line):
            f.error("# или диграф внутри строки кода", n)
        for word in re.findall(r"[A-Za-z_]\w*", line):
            if word in WORDS:
                f.error(f"{WORDS[word]} — в эффекте нельзя", n)
            elif "__" in word or re.match(r"_[A-Z]", word):
                f.error(f"{word}: имена с двойным подчёркиванием — внутренности компилятора", n)
            elif word.startswith("LAMP_") or word == "PROGMEM":
                f.error(f"{word}: это устройство прошивки, эффекту недоступно", n)
        if re.search(r"\b(while\s*\(\s*(true|1)\s*\)|for\s*\(\s*;\s*;)", line):
            f.note("бесконечный цикл: видно ли, что он кончится?", n)
        for number in re.findall(r"\b(0[xX][0-9a-fA-F]+|\d{9,})[uUlL]*\b", line):
            value = int(number, 0) if number[:2].lower() == "0x" else int(number)
            if 0x3FF00000 <= value < 0x40400000 or 0x60000000 <= value < 0x60002000:
                f.note(f"число {number} похоже на адрес в памяти лампы", n)
    for m in re.finditer(r"\[\s*\[([^\]]*)\]\s*\]", code):
        if m[1].strip() not in ATTRIBUTES:
            f.error(f"атрибут [[{m[1].strip()}]]", code.count("\n", 0, m.start()) + 1)
    if len(re.findall(r"\[\s*\[", code)) != len(re.findall(r"\[\s*\[([^\]]*)\]\s*\]", code)):
        f.error("[[ не от разрешённого атрибута")
    return code


# ------------------------------------------------------------------- the tree
# What clang warns about only when it is sure.
CERTAIN = {
    "array-bounds": "индекс за границей массива",
    "return-stack-address": "функция возвращает ссылку на свою локальную переменную",
    "dangling": "ссылка на то, чего уже нет",
    "infinite-recursion": "рекурсия без конца",
}


def allowed_names():
    return {line.split("#")[0].strip() for line in API.read_text(encoding="utf-8").splitlines()} - {""}


def qualified(c):
    """core::Param::on; a constructor and an operator are their class."""
    from clang.cindex import CursorKind
    names = []
    if c.kind == CursorKind.CONSTRUCTOR or c.kind == CursorKind.CONVERSION_FUNCTION or \
            re.match(r"operator\b", c.spelling) and c.semantic_parent.kind.is_declaration():
        c = c.semantic_parent if c.semantic_parent.spelling else c
    while c is not None and c.kind != CursorKind.TRANSLATION_UNIT:
        if c.spelling and c.spelling != "fl" and not c.spelling.startswith("__"):
            names.append(c.spelling)
        c = c.semantic_parent
    return "::".join(reversed(names))


def writable_pointer(t):
    """A pointer something could be written through, or one to a function,
    also inside arrays and behind references."""
    from clang.cindex import TypeKind
    t = t.get_canonical()
    while True:
        if t.kind in (TypeKind.CONSTANTARRAY, TypeKind.INCOMPLETEARRAY, TypeKind.VARIABLEARRAY):
            t = t.element_type.get_canonical()
        elif t.kind in (TypeKind.LVALUEREFERENCE, TypeKind.RVALUEREFERENCE):
            t = t.get_pointee().get_canonical()
        else:
            break
    if t.kind == TypeKind.MEMBERPOINTER:
        return True
    if t.kind != TypeKind.POINTER:
        return False
    to = t.get_pointee()
    return not to.is_const_qualified() or to.get_canonical().kind == TypeKind.POINTER


def parse(path):
    import clang.cindex as ci
    fastled = ROOT / ".pio/libdeps/preview/FastLED/src"
    if not (fastled / "FastLED.h").exists():
        subprocess.run(["pio", "pkg", "install", "-s", "-d", str(ROOT), "-e", "preview"], check=True)
    # The compiler's own headers (stddef.h) are not in the libclang package.
    own = subprocess.run(["gcc", "-print-file-name=include"], capture_output=True, text=True, check=True).stdout.strip()
    return ci.Index.create().parse(str(path), args=[
        "-x", "c++", "-std=gnu++17", "-DMATRIX_WIDTH=16", "-DMATRIX_HEIGHT=16", "-DMATRIX_WRAP_X=1",
        "-DEFFECT_ARENA_SIZE=1536", "-DFASTLED_STUB_IMPL", f"-I{ROOT / 'src'}", f"-I{fastled}", "-idirafter", own])


def check_tree(path, f, allowed=None):
    """The same file as the compiler understands it: aliases, macros and
    conversions are already resolved here."""
    from clang.cindex import CursorKind as K, TypeKind as T
    allowed = allowed_names() if allowed is None else allowed
    tu = parse(path)
    me = str(path)
    serious = [d for d in tu.diagnostics if d.severity >= 3]
    for d in serious[:5]:
        here = d.location.file and d.location.file.name == me
        f.error(f"не компилируется: {d.spelling}", d.location.line if here else None)
    if serious:
        return
    for d in tu.diagnostics:
        if d.location.file and d.location.file.name == me:
            for option, text in CERTAIN.items():
                if option in (d.option or ""):
                    f.error(text, d.location.line)
    source = path.read_text(encoding="utf-8").split("\n")
    macro_line = next(n for n, line in enumerate(source, 1) if line.startswith("REGISTER_EFFECT"))
    ours = [c for c in tu.cursor.get_children() if c.location.file and c.location.file.name == me]

    pointers = {T.POINTER, T.MEMBERPOINTER, T.OBJCOBJECTPOINTER, T.BLOCKPOINTER}
    numbers = {T.BOOL, T.CHAR_U, T.UCHAR, T.USHORT, T.UINT, T.ULONG, T.ULONGLONG, T.CHAR_S, T.SCHAR, T.SHORT, T.INT,
               T.LONG, T.LONGLONG, T.FLOAT, T.DOUBLE, T.ENUM, T.VOID}
    calls = defaultdict(set)
    api_seen = set()

    def visit(c, function):
        line, kind = c.location.line, c.kind
        if line == macro_line:
            return
        if kind.name not in KINDS:
            f.error(f"конструкция языка не из списка: {kind.name}", line)
            return
        t = c.type.get_canonical() if c.type else None
        if kind in (K.FUNCTION_DECL, K.CXX_METHOD, K.CONSTRUCTOR):
            function = c.get_usr()
            if c.get_definition() is None:
                f.error(f"функция {c.spelling} объявлена, но не написана", line)
            if kind != K.CONSTRUCTOR and writable_pointer(c.result_type):
                f.error("функция возвращает указатель, через который можно писать", line)
        if kind in (K.VAR_DECL, K.FIELD_DECL, K.PARM_DECL, K.TYPEDEF_DECL, K.TYPE_ALIAS_DECL):
            of = c.underlying_typedef_type if kind in (K.TYPEDEF_DECL, K.TYPE_ALIAS_DECL) else c.type
            if writable_pointer(of):
                f.error(f"{c.spelling}: указатель, через который можно писать; возьми ссылку или индекс", line)
            if kind in (K.TYPEDEF_DECL, K.TYPE_ALIAS_DECL) and \
                    of.get_canonical().kind in (T.LVALUEREFERENCE, T.RVALUEREFERENCE):
                f.error(f"{c.spelling}: имя для ссылочного типа", line)
            if kind == K.PARM_DECL and t.kind in (T.UNEXPOSED, T.INVALID, T.DEPENDENT, T.AUTO):
                f.error("параметр auto — это шаблон, напиши тип", line)
        if kind == K.CSTYLE_CAST_EXPR and t.kind != T.VOID:
            f.error("приведение вида (тип)x; пиши тип(x)", line)
        if kind == K.CXX_STATIC_CAST_EXPR and (t.kind not in numbers or
                                               any(k.kind == K.TYPE_REF and k.type.get_canonical().kind == T.RECORD
                                                   for k in c.get_children())):
            f.error("static_cast разрешён только к числам", line)
        if kind == K.CXX_FUNCTIONAL_CAST_EXPR and t.kind in pointers:
            f.error("приведение к указателю", line)
        if kind == K.CXX_REINTERPRET_CAST_EXPR:  # only CORE_READ_BYTE gets here, the word itself is refused
            of = list(c.get_children())[-1].type.get_canonical()
            if of.kind not in pointers | {T.CONSTANTARRAY}:
                f.error("CORE_READ_BYTE читает по числу, а не из своей таблицы", line)
        if kind in (K.BINARY_OPERATOR, K.COMPOUND_ASSIGNMENT_OPERATOR, K.UNARY_OPERATOR) and t.kind in pointers \
                and not t.get_pointee().is_const_qualified() and kind != K.UNARY_OPERATOR:
            f.error("сдвиг указателя, через который можно писать", line)
        if kind == K.UNARY_OPERATOR and t.kind in pointers and not t.get_pointee().is_const_qualified():
            f.error("адрес, по которому можно писать; возьми ссылку", line)
        if kind == K.ARRAY_SUBSCRIPT_EXPR:
            base = next(iter(c.get_children()))
            while base.kind in (K.UNEXPOSED_EXPR, K.PAREN_EXPR) and base.type.get_canonical().kind in pointers:
                inner = list(base.get_children())
                if len(inner) != 1:
                    break
                base = inner[0]
            b = base.type.get_canonical()
            if b.kind in pointers and not b.get_pointee().is_const_qualified():
                f.error("индекс у указателя, через который можно писать", line)
        if kind == K.CALL_EXPR and any(writable_pointer(a.type) for a in c.get_arguments() if a is not None):
            f.error("в функцию уходит указатель, через который можно писать (массив — тоже); передай ссылку", line)
        r = c.referenced
        if r is not None and r.location.file and r.location.file.name != me or \
                r is not None and not r.location.file:
            if r.kind not in (K.NAMESPACE, K.ENUM_CONSTANT_DECL, K.FIELD_DECL, K.PARM_DECL, K.INVALID_FILE):
                name = qualified(r)
                api_seen.add(name)
                if name not in allowed:
                    f.error(f"{name}: нет в списке store/community-api.txt", line)
        elif r is not None and r.kind in (K.FUNCTION_DECL, K.CXX_METHOD) and function and kind.is_expression():
            calls[function].add(r.get_usr())
        if kind == K.MEMBER_REF_EXPR and c.spelling in ("year", "month", "day", "weekday") and r is not None \
                and qualified(r).startswith("core::Clock"):
            f.note(f"зависит от даты ({c.spelling}): проверь, что будет в другой день", line)
        for child in c.get_children():
            visit(child, function)

    for c in ours:
        if c.location.line == macro_line:
            continue
        if c.kind != K.NAMESPACE or c.spelling:
            f.error("вне безымянного namespace должен быть только REGISTER_EFFECT", c.location.line)
        visit(c, None)
    for start in calls:
        seen, todo = set(), list(calls[start])
        while todo:
            u = todo.pop()
            if u == start:
                f.error("рекурсия: у лампы 4 КБ стека")
                todo.clear()
            elif u not in seen:
                seen.add(u)
                todo += calls.get(u, ())
    return api_seen


# ----------------------------------------------------------- the lamp's own code
def check_macros(tc, path, code, f):
    out = module.run([tc.cxx, *tc.flags, "-include", module.MODULES / "ModulePrefix.h", "-dM", "-E", path])
    macros = set(re.findall(r"^#define (\w+)", out, re.M))
    for n, line in enumerate(code.split("\n"), 1):
        for word in re.findall(r"[A-Za-z_]\w*", line):
            if word in macros and word not in MACROS and not line.lstrip().startswith("#"):
                f.error(f"{word}: в сборке для лампы это макрос, назови иначе", n)


def check_module(path, f):
    """Compiled for the lamp and linked against its functions alone."""
    tc = module.Toolchain()
    code = blank(path.read_text(encoding="utf-8"), Findings())
    try:
        check_macros(tc, path, code, f)
        if f.errors:
            return
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            tc.compile(path, t / "effect.o", ["-include", module.MODULES / "ModulePrefix.h", "-fstack-usage"])
            listing = tc.tool("objdump", "-d", t / "effect.o")
            for m in sorted(set(SPECIAL.findall(listing))):
                f.error(f"в машинном коде команда {m}, обычный эффект так не собирается")
            if "\till" in listing:  # GCC's own answer to code that can only go wrong
                f.note("компилятор поставил команду аварийной остановки: где-то неопределённое поведение")
            deepest = 0
            for line in (t / "effect.su").read_text().splitlines():
                where, size, kind = line.rsplit("\t", 2)
                deepest = max(deepest, int(size))
                if int(size) > MAX_STACK or "dynamic" in kind and "bounded" not in kind:
                    f.error(f"{where.split(':', 3)[-1]}: {size} байт стека ({kind}), можно {MAX_STACK}; "
                            "большой массив сделай полем эффекта")
            r = subprocess.run([sys.executable, str(ROOT / "tools/module.py"), "build", "--out", str(t),
                                str(path.with_suffix(""))], cwd=ROOT, capture_output=True, text=True, timeout=120)
            if r.returncode:
                missing = sorted(set(re.findall(r"undefined reference to `([^']+)'", r.stdout)))
                if missing:
                    f.error("прошивка не даёт эффектам функций: " + ", ".join(missing))
                else:
                    f.error("не собирается модулем: " + r.stdout.strip()[-800:])
                return
            data = (t / f"{path.stem}.slm").read_bytes()
    except (module.ModuleError, subprocess.TimeoutExpired) as e:
        f.error(f"не собирается для лампы: {str(e)[-800:]}")
        return
    b = store.module_build(store.read_effect(path, community=True), data)
    f.facts.append(f"модуль {b['size']} Б, во флеше {b['flash'] // 1024} КБ, в RAM {b['arena']} из 768 Б, "
                   f"стек до {deepest} Б на функцию")
    if b["flash"] > MAX_IMAGE:
        f.error(f"занимает {b['flash'] // 1024} КБ флеша, можно {MAX_IMAGE // 1024}")
    elif b["flash"] > BIG_IMAGE:
        f.note(f"занимает {b['flash'] // 1024} КБ флеша; обычный эффект — 4 или 8")


# --------------------------------------------------------------------- running
def build_program(path, name, change=None):
    def only_this(ini):
        s = ini["env:preview"]
        s["build_src_filter"] = f"-<*> +<preview/> +<core/> +<{os.path.relpath(path, ROOT / 'src')}>"
        if change:
            s["build_flags"] += "\n" + change
    ini = store.derived_ini(WORK / f"{name}.ini", only_this)
    return store.pio(ini, "preview", WORK / name) / "program"


def sandboxed(program, writable, name):
    """A script that runs the program with no network, no home directory and
    nothing to write to but its output. On a CI runner without bubblewrap the
    runner itself is the sandbox."""
    script = WORK / f"{name}.sh"
    run = [str(program)]
    if shutil.which("bwrap"):
        run = ["bwrap", "--unshare-all", "--die-with-parent", "--new-session", "--clearenv", "--ro-bind", "/usr", "/usr",
               *(x for d in ("/lib", "/lib64", "/bin") for x in ("--ro-bind-try", d, d)), "--proc", "/proc",
               "--dev", "/dev", "--setenv", "ASAN_OPTIONS", "detect_leaks=0", "--ro-bind", str(program), "/program",
               "--bind", str(writable), str(writable), "/program"]
    elif not os.environ.get("CI"):
        raise store.StoreError("нет bubblewrap (bwrap): чужой код без песочницы здесь не запускаю")
    quoted = " ".join("'" + x.replace("'", "'\\''") + "'" for x in run)
    script.write_text(f"#!/bin/sh\nulimit -t 120 -f 1048576\nexport ASAN_OPTIONS=detect_leaks=0\nexec {quoted} \"$@\"\n")
    script.chmod(0o755)
    return str(script)


def variants(effect, preview):
    """The defaults, then every parameter at its extremes, one at a time."""
    base = preview.defaults_of(effect)
    yield "по умолчанию", base
    for p in effect["params"]:
        if p["kind"] == "text":
            continue
        for v in preview.sweep_values(p):
            if v != p["def"] and v != []:
                yield preview.value_label(p, v), {**base, p["key"]: v}


def check_run(path, f, out):
    import json

    import preview
    tmp = Path(tempfile.mkdtemp(dir=WORK))
    try:
        checked = sandboxed(build_program(path, "san", "-fsanitize=address,undefined\n-fno-sanitize-recover=undefined\n"
                                                       "-O1\n-g1\n-lasan\n-lubsan"), tmp, "san")
        plain = sandboxed(build_program(path, "plain"), tmp, "plain")
        listed = subprocess.run([plain, "--list"], capture_output=True, text=True, timeout=30)
        if listed.returncode:
            f.error("падает при создании: " + listed.stderr.strip()[-300:])
            return
        effect = json.loads(listed.stdout.splitlines()[0])
        keys = [p["key"] for p in effect["params"]]
        if len(set(keys)) != len(keys):
            f.error("два параметра с одним ключом")

        def dies(label, values, *extra):
            cmd = [checked, "--effect", effect["name"], "--out", str(tmp / "san.rgb"), "--jitter", *extra]
            for k, v in values.items():
                for one in v if isinstance(v, list) else [v]:
                    cmd += ["--set", f"{k}={one}"]
            try:
                r = subprocess.run(cmd, capture_output=True, text=True, timeout=90)
            except subprocess.TimeoutExpired:
                f.error(f"зависает ({label})")
                return True
            if r.returncode:
                what = re.search(r"([\w./]+\.\w+:\d+):\d+: runtime error: (.*)|ERROR: AddressSanitizer: ([\w-]+)", r.stderr)
                where = re.search(rf"{re.escape(path.name)}:(\d+)", r.stderr)
                f.error(f"ошибка при работе ({label}): {(what[2] or what[3]) if what else r.stderr.strip()[-300:] or r.returncode}",
                        where and where[1])
            return bool(r.returncode)

        runs = 0
        for label, values in variants(effect, preview):
            runs += 1
            if dies(label, values, "--seconds", "8", "--time", "2026-12-31 23:59:56", "--text", "Ж" * 32):
                return
        base = preview.defaults_of(effect)
        for label, extra in (("нет времени и текста", ("--text", "")), ("десять минут", ("--time", "23:55", "--seconds", "600"))):
            runs += 1
            if dies(label, base, *extra):
                return
        f.facts.append(f"{runs} прогонов под санитайзерами без ошибок")

        preview.BINARY = plain
        args = SimpleNamespace(seconds=6.0, warmup=2.0, fps=60.0, seed=1, jitter=False, brightness=None, display="srgb",
                               text=None, time="12:34:56", frames=18, burst=6, cols=6, pitch=12, roll=0, anim="webp",
                               blocks=6, out=str(out))
        worst = None
        for n, (label, values) in enumerate(variants(effect, preview)):
            run = preview.render(args, effect["name"], values, str(tmp), "run")
            m = preview.metrics(run)
            if worst is None or m["strobe"] > worst[1]["strobe"]:
                worst = label, m
            if "seam" in preview.warnings(m):
                f.error(f"виден шов между колонками 15 и 0 ({label}): seam {m['seam']}")
            if n == 0:
                f.facts.append("картинка: " + preview.metrics_text(m))
                if m["lit"] < 0.002:
                    f.error("с настройками по умолчанию ничего не светится")
                if "steps" in preview.warnings(m):
                    f.note("движется заметными шагами")
                preview.contact_sheet(args, effect, run, m).save(out / "sheet.png", optimize=True)
                args.roll = 8
                preview.contact_sheet(args, effect, run, m).save(out / "sheet-back.png", optimize=True)
                args.roll = 0
                preview.animation(args, run, out / "sheet.webp")
        if worst[1]["strobe"] >= STROBE:
            f.error(f"мигает ({worst[0]}): strobe {worst[1]['strobe']}, можно меньше {STROBE}")
        elif worst[1]["strobe"] >= STROBE / 6:
            f.note(f"местами мигает ({worst[0]}): strobe {worst[1]['strobe']}")

        factor = preview.calibration()[1]
        args.frames, args.warmup = 60, 2.0
        cost, at = max((preview.bench(args, effect["name"], v)["best_ns"] * factor / 1e6, label)
                       for label, v in preview.perf_configs(effect))
        flags = preview.cost_flags(str(path))[0]
        f.facts.append(f"кадр примерно {cost:.1f} мс из {COST_MS} ({at.replace('defaults', 'по умолчанию')}); оценка с точностью до двух раз"
                       + (f", в циклах {flags}" if flags else ""))
        if cost > COST_MS_MAX:
            f.error(f"кадр слишком дорогой: около {cost:.1f} мс")
        elif cost > COST_MS:
            f.note("кадр дороже бюджета, проверь на лампе")
    except (subprocess.TimeoutExpired, store.StoreError) as e:
        f.error(str(e)[-1500:])
    except SystemExit as e:  # preview.py stops the program when a render fails
        f.error(f"превью не получилось: {e}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


# ------------------------------------------------------------------- the report
def review(path, run=True):
    """All checks in the order of trust: each one is allowed to assume what the
    ones before it have established."""
    f = Findings()
    path = Path(os.path.abspath(path))
    check_text(path, f)
    try:
        effect = store.read_effect(path, community=True)
        others = [e for e in store.read_effects() if e.path != path]
        for text in store.clashes([*others, effect]):
            f.error(text)
        if effect.category == "System":
            f.error("категория System — для проверки самой лампы")
    except (store.StoreError, UnicodeDecodeError) as e:
        f.error(str(e))
    out = OUT / path.stem
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    if not f.errors:
        # A copy: what was checked is what is compiled.
        copy = WORK / "src" / path.name
        shutil.rmtree(copy.parent, ignore_errors=True)
        copy.parent.mkdir(parents=True)
        shutil.copyfile(path, copy)
        check_tree(copy, f)
        if not f.errors:
            check_module(copy, f)
        if not f.errors and run:
            check_run(copy, f, out)
    return f, out


def text_report(name, f):
    lines = [f"# {name}: " + ("принять нельзя" if f.errors else "проверка пройдена"), ""]
    for title, items in (("Исправить", f.errors), ("Посмотреть глазами", f.notes), ("Измерено", f.facts)):
        if items:
            lines += [f"## {title}", "", *(f"- {plain(x)}" for x in items), ""]
    if not f.errors:
        lines += ["Код всё равно читает человек: чего эта проверка не видит, написано в docs/store-authors.md.", ""]
    return "\n".join(lines)


def plain(text):
    """Pieces of somebody's source end up in a GitHub summary: no markup."""
    return re.sub(r"([\\`*_\[\]<>|#@])", r"\\\1", " ".join(text.split()))[:1500]


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("file", type=Path)
    p.add_argument("--no-run", action="store_true", help="do not run it: the text, the tree and the module only")
    args = p.parse_args()
    if not args.file.is_file():
        sys.exit(f"store: нет файла {args.file}")
    f, out = review(args.file, run=not args.no_run)
    report = text_report(args.file.name, f)
    (out / "report.md").write_text(report, encoding="utf-8")
    print(report)
    print(f"{out}")
    sys.exit(1 if f.errors else 0)


if __name__ == "__main__":
    main()
