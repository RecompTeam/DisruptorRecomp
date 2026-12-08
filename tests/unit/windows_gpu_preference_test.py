"""Inspect the linked game's GPU preference exports without starting the game."""

import ctypes
import sys
from ctypes import wintypes
from pathlib import Path


def check_preferences(executable: Path) -> None:
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.LoadLibraryExW.argtypes = [wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD]
    kernel.LoadLibraryExW.restype = wintypes.HMODULE
    kernel.GetProcAddress.argtypes = [wintypes.HMODULE, ctypes.c_char_p]
    kernel.GetProcAddress.restype = ctypes.c_void_p
    kernel.FreeLibrary.argtypes = [wintypes.HMODULE]
    kernel.FreeLibrary.restype = wintypes.BOOL

    dont_resolve_imports = 1  # DONT_RESOLVE_DLL_REFERENCES maps the executable without initializing it.
    module = kernel.LoadLibraryExW(str(executable.resolve(strict=True)), None, dont_resolve_imports)
    if not module:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        for name in (b"NvOptimusEnablement", b"AmdPowerXpressRequestHighPerformance"):
            address = kernel.GetProcAddress(module, name)
            if not address or ctypes.c_uint32.from_address(address).value != 1:
                raise AssertionError(f"{executable.name}: {name.decode()} must be exported with value 1")
    finally:
        kernel.FreeLibrary(module)


if __name__ == "__main__":
    check_preferences(Path(sys.argv[1]))
    print("Windows GPU preference exports: PASS")
