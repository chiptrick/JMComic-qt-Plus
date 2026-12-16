# coding:utf-8
"""静态检查 sr_qnn 的 C++ 接口与 Python ctypes 绑定是否一致

Android 原生库没法在 Windows 上编译，所以用这个脚本做“接口漂移”检查：
    1. sr_qnn.h 里声明的 srq_* 函数，必须在 sr_qnn.cpp 里有定义(返回/参数类型一致)
    2. python 侧 ctypes 绑定/调用的 srq_* 函数，必须在头文件里声明
    3. 每个函数的参数个数、参数类型与顺序、返回类型要与头文件声明一致

解析不到任何声明/定义/绑定(正则失配)时直接判失败，绝不把"0 个"当成接口一致。

用法: python android/tools/check_interfaces.py
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
HEADER = os.path.join(ROOT, "android", "sr_qnn", "cpp", "sr_qnn.h")
SOURCE = os.path.join(ROOT, "android", "sr_qnn", "cpp", "sr_qnn.cpp")
PYTHON = os.path.join(ROOT, "android", "sr_qnn", "__init__.py")


def Read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def NormalizeCType(ctype):
    """ C 类型声明 -> 规范化的类型名(忽略 const / 空白差异) """
    text = re.sub(r"\bconst\b", " ", ctype or "")
    text = re.sub(r"\s+", " ", text).strip()
    text = re.sub(r"\s*\*\s*", "*", text)
    mapping = {
        "void": "void",
        "int": "int",
        "double": "double",
        "char*": "char*",
        "void*": "void*",
        # ctypes 侧按 c_void_p 传原始字节(不区分 unsigned char* 与 void*)
        "unsigned char*": "void*",
        "int*": "int*",
        "SrqResult*": "SrqResult*",
    }
    return mapping.get(text, text)


def NormalizeCtypes(expr):
    """ python ctypes 表达式 -> 与 NormalizeCType 同口径的类型名 """
    mapping = {
        "ctypes.c_int": "int",
        "ctypes.c_double": "double",
        "ctypes.c_char_p": "char*",
        "ctypes.c_void_p": "void*",
        "ctypes.POINTER(SrqResult)": "SrqResult*",
        "ctypes.POINTER(ctypes.c_int)": "int*",
        "None": "void",
    }
    text = (expr or "").strip()
    return mapping.get(text, text)


def NormalizeParamDecls(params):
    """ 参数声明串 -> [类型...]（按顺序，去掉末尾参数名与 const） """
    text = (params or "").strip()
    if not text or text == "void":
        return []
    result = []
    for raw in text.split(","):
        raw = raw.strip()
        if not raw:
            continue
        match = re.match(r"^(.*?[\s\*])([A-Za-z_]\w*)$", raw)
        if match:
            ctype = match.group(1)
        else:
            ctype = raw
        result.append(NormalizeCType(ctype))
    return result


def ParseHeaderParams(text):
    """ 解析头文件声明 -> {函数名: {"ret": 返回类型, "params": [参数类型...]}} """
    result = {}
    body = text.split("extern \"C\"")[-1]
    for match in re.finditer(r"([A-Za-z_][\w \*]*?)\s+(srq_\w+)\s*\(([^;]*?)\)\s*;",
                             body, re.S):
        name = match.group(2)
        result[name] = {
            "ret": NormalizeCType(match.group(1)),
            "params": NormalizeParamDecls(match.group(3)),
        }
    return result


def ParseSourceDefines(text):
    """ 解析 sr_qnn.cpp 里的函数定义 -> {函数名: {"ret": 返回类型, "params": [...]}} """
    result = {}
    for match in re.finditer(
            r"^\s*([A-Za-z_][\w \*]*?)\s+(srq_\w+)\s*\(([^)]*)\)\s*\{", text, re.M):
        name = match.group(2)
        result[name] = {
            "ret": NormalizeCType(match.group(1)),
            "params": NormalizeParamDecls(match.group(3)),
        }
    return result


def ParsePython(text):
    """ 解析 ctypes 绑定 -> {函数名: {"ret": 返回类型, "params": [argtypes 类型...]}} """
    binds = {}
    for match in re.finditer(r"lib\.(srq_\w+)\.argtypes\s*=\s*\[([^\]]*)\]", text, re.S):
        name = match.group(1)
        args = [a for a in match.group(2).split(",") if a.strip()]
        binds.setdefault(name, {"ret": None})["params"] = [NormalizeCtypes(a) for a in args]
    for match in re.finditer(r"lib\.(srq_\w+)\.restype\s*=\s*([^\n#]+)", text):
        name = match.group(1)
        binds.setdefault(name, {"params": []})["ret"] = NormalizeCtypes(match.group(2))
    used = set(re.findall(r"_lib\.(srq_\w+)\s*\(", text))
    used |= set(binds.keys())
    return binds, used


def FormatSig(sig):
    return "{} ({})".format(sig.get("ret") or "?", ", ".join(sig.get("params") or []))


def Main():
    header = ParseHeaderParams(Read(HEADER))
    defines = ParseSourceDefines(Read(SOURCE))
    binds, used = ParsePython(Read(PYTHON))
    errors = []

    # 解析守卫：正则失配(解析 0 个)不是"接口一致"，必须判失败
    if not header:
        errors.append("sr_qnn.h 未解析到任何 srq_* 声明(正则失配?)")
    if not defines:
        errors.append("sr_qnn.cpp 未解析到任何 srq_* 定义(正则失配?)")
    if not binds:
        errors.append("sr_qnn/__init__.py 未解析到任何 srq_* ctypes 绑定(正则失配?)")
    if not used:
        errors.append("sr_qnn/__init__.py 未解析到任何 srq_* 调用(正则失配?)")

    for name in sorted(header):
        if name not in defines:
            errors.append("头文件声明了 {} 但 sr_qnn.cpp 里没有定义".format(name))
        elif defines[name] != header[name]:
            errors.append("{} 定义与头文件声明不一致: 头文件 {}, 定义 {}".format(
                name, FormatSig(header[name]), FormatSig(defines[name])))
    for name in sorted(defines):
        if name not in header:
            errors.append("sr_qnn.cpp 定义了 {} 但 sr_qnn.h 里没有声明".format(name))
    for name in sorted(used):
        if name not in header:
            errors.append("python 用了 {} 但 sr_qnn.h 里没有声明".format(name))
    for name in sorted(binds):
        if name not in header:
            continue
        decl = header[name]
        bind = binds[name]
        if bind.get("ret") is None:
            errors.append("{} 缺少 restype 绑定(无法校验返回类型)".format(name))
        elif bind["ret"] != decl["ret"]:
            errors.append("{} 返回类型不一致: C {}, python restype {}".format(
                name, decl["ret"], bind["ret"]))
        if bind["params"] != decl["params"]:
            if len(bind["params"]) != len(decl["params"]):
                errors.append("{} 参数个数不一致: C {} 个 ({}), python argtypes {} 个 ({})".format(
                    name, len(decl["params"]), ", ".join(decl["params"]),
                    len(bind["params"]), ", ".join(bind["params"])))
            else:
                errors.append("{} 参数类型/顺序不一致: C ({}), python ({})".format(
                    name, ", ".join(decl["params"]), ", ".join(bind["params"])))
    # 头文件里声明但 python 完全没绑定的(允许，但要提示)
    unbound = sorted(set(header) - used)
    if unbound:
        print("[warn] 头文件有但 python 未使用: {}".format(", ".join(unbound)))

    print("已检查: C 声明 {} 个, C 定义 {} 个, python 绑定 {} 个".format(
        len(header), len(defines), len(binds)))
    if errors:
        print("\n发现 {} 个接口不一致问题:".format(len(errors)))
        for item in errors:
            print("  - {}".format(item))
        return 1
    print("接口一致，检查通过")
    return 0


if __name__ == "__main__":
    sys.exit(Main())
