#!/usr/bin/env python3
import argparse
import os
import shutil
import subprocess
import sys

SYSTEM_DLLS = {
    "kernel32.dll", "user32.dll", "gdi32.dll", "advapi32.dll", "shell32.dll",
    "ole32.dll", "oleaut32.dll", "ws2_32.dll", "shlwapi.dll", "version.dll",
    "setupapi.dll", "avicap32.dll", "winmm.dll", "secur32.dll", "crypt32.dll",
    "ncrypt.dll", "bcrypt.dll", "netapi32.dll", "imm32.dll", "d3d11.dll",
    "d3d12.dll", "dxgi.dll", "opengl32.dll", "comctl32.dll", "comdlg32.dll",
    "dwmapi.dll", "uxtheme.dll", "dnsapi.dll", "iphlpapi.dll", "mpr.dll",
    "winhttp.dll", "wininet.dll", "usp10.dll", "ntdll.dll", "mswsock.dll",
    "msvcrt.dll", "ucrtbase.dll", "msimg32.dll", "dwrite.dll", "rpcrt4.dll",
    "userenv.dll", "authz.dll",
}


def get_pe_imports(filepath):
    try:
        import pefile
        pe = pefile.PE(filepath, fast_load=True)
        pe.parse_data_directories(
            directories=[pefile.DIRECTORY_ENTRY_TYPES["IMAGE_DIRECTORY_ENTRY_IMPORT"]]
        )
        imports = []
        if hasattr(pe, "DIRECTORY_ENTRY_IMPORT"):
            for entry in pe.DIRECTORY_ENTRY_IMPORT:
                imports.append(entry.dll.decode("utf-8", errors="ignore"))
        return imports
    except Exception:
        try:
            res = subprocess.run(
                ["x86_64-w64-mingw32-objdump", "-p", filepath],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                check=False,
            )
            imports = []
            for line in res.stdout.splitlines():
                if "DLL Name:" in line:
                    imports.append(line.split("DLL Name:", 1)[1].strip())
            return imports
        except Exception:
            return []


def find_dll(dll_name, search_dirs):
    target_lower = dll_name.lower()
    for d in search_dirs:
        if not os.path.isdir(d):
            continue
        direct = os.path.join(d, dll_name)
        if os.path.isfile(direct):
            return direct
        for entry in os.listdir(d):
            if entry.lower() == target_lower:
                full = os.path.join(d, entry)
                if os.path.isfile(full):
                    return full
    return None


def main():
    parser = argparse.ArgumentParser(description="Collect PE DLL dependencies.")
    parser.add_argument("--search-dir", action="append", default=[], help="Directory to search for DLLs")
    parser.add_argument("--dest", required=True, help="Destination directory for collected DLLs")
    parser.add_argument("roots", nargs="+", help="Root PE binaries (.exe / .dll)")
    args = parser.parse_args()

    dest_dir = os.path.abspath(args.dest)
    os.makedirs(dest_dir, exist_ok=True)
    search_dirs = [os.path.abspath(d) for d in args.search_dir if d]

    root_files = [os.path.abspath(p) for p in args.roots if os.path.isfile(p)]
    if not root_files:
        return 0

    seen = set()
    queue = list(root_files)
    collected = {}

    while queue:
        curr = queue.pop(0)
        for imp in get_pe_imports(curr):
            imp_lower = imp.lower()
            if imp_lower in seen:
                continue
            seen.add(imp_lower)
            if imp_lower.startswith(("api-ms-win", "ext-ms-")) or imp_lower in SYSTEM_DLLS:
                continue

            dll_path = find_dll(imp, search_dirs)
            if dll_path:
                collected[imp_lower] = dll_path
                queue.append(dll_path)

    for _, src_path in sorted(collected.items()):
        dest_file = os.path.join(dest_dir, os.path.basename(src_path))
        if not os.path.isfile(dest_file) or os.path.getsize(dest_file) != os.path.getsize(src_path):
            shutil.copy2(src_path, dest_file)

    print(f"[collect_win_libs] Collected {len(collected)} Windows runtime DLLs for {dest_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
