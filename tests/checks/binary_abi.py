"""Stage 3: Objective binary/ELF, dual-ABI Symbols.def, DT_NEEDED, TEXTREL, and real JNI checks.

Backed by official Android NDK LLVM tools (llvm-nm, llvm-readelf).
"""

from __future__ import annotations

import re
import struct
import subprocess
import tempfile
import zipfile
from pathlib import Path
from typing import Dict, List, Optional, Set, Tuple

from .common import (
    ANDROID_NDK_PUBLIC_LIBS,
    ELF_EXPECTED,
    PROPRIETARY_JNILIBS,
    REPO_JNILIBS,
    REPO_ROOT,
    Runner,
    find_ndk_tool,
)

SYMBOLS_DEF = REPO_ROOT / "app/src/main/cpp/SAMPMOBILE/Game/Engine/Symbols.def"
SO_GTASA = {
    "arm64-v8a": REPO_ROOT / "app/src/main/jniLibs/arm64-v8a/libGTASA.so",
    "armeabi-v7a": REPO_ROOT / "app/src/main/jniLibs/armeabi-v7a/libGTASA.so",
}

OWN_LIBS = ("libSAMPMOBILE.so", "libSAMPArchive.so", "libSCAnd.so")

# arm64 libraries on the core game path that MUST ship with 16KB-aligned PT_LOAD
# segments (Android 15+/16 16KB-page kernels). Mod-ecosystem libs (AML/luajit/
# monetloader) are player-optional and load only when the corresponding toggle is
# on, so they are reported informationally instead of failing the gate.
ARM64_16K_REQUIRED = {
    "libAML.so",
    "libBASS.so",
    "libbass_ssl.so",
    "libc++_shared.so",
    "libGTASA.so",
    "libOpenAL64.so",
}


def _load_segment_aligns(so_path: Path) -> List[int]:
    """Pure-python PT_LOAD p_align parser (32/64-bit ELF, no external tools)."""
    data = so_path.read_bytes()
    if len(data) < 0x40 or data[:4] != b"\x7fELF":
        return []
    is64 = data[4] == 2
    endian = "<" if data[5] == 1 else ">"
    if is64:
        e_phoff = struct.unpack_from(endian + "Q", data, 0x20)[0]
        e_phentsize = struct.unpack_from(endian + "H", data, 0x36)[0]
        e_phnum = struct.unpack_from(endian + "H", data, 0x38)[0]
    else:
        e_phoff = struct.unpack_from(endian + "I", data, 0x1C)[0]
        e_phentsize = struct.unpack_from(endian + "H", data, 0x2A)[0]
        e_phnum = struct.unpack_from(endian + "H", data, 0x2C)[0]
    aligns: List[int] = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        if off + e_phentsize > len(data):
            break
        p_type = struct.unpack_from(endian + "I", data, off)[0]
        if p_type != 1:  # PT_LOAD
            continue
        if is64:
            aligns.append(struct.unpack_from(endian + "Q", data, off + 0x30)[0])
        else:
            aligns.append(struct.unpack_from(endian + "I", data, off + 0x1C)[0])
    return aligns


def _load_dynamic_exports(nm_bin: Path, so_path: Path) -> Dict[str, str]:
    out = subprocess.check_output(
        [str(nm_bin), "-D", "--defined-only", str(so_path)],
        text=True,
        errors="ignore",
    )
    exports: Dict[str, str] = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 3:
            exports[parts[2]] = parts[1]
    return exports


def _parse_symbols_def(path: Path) -> List[Tuple[str, str, str, str, str]]:
    pat_data = re.compile(r'^\s*SYM_DATA\(\s*(\w+)\s*,\s*"([^"]+)"\s*,\s*([^,]+?)\s*,\s*(Required|Optional)\s*\)')
    pat_fn = re.compile(r'^\s*SYM_FN\(\s*(\w+)\s*,\s*"([^"]+)"\s*,\s*([^,]+?)\s*,\s*(Required|Optional)\s*\)')
    pat_abi = re.compile(
        r'^\s*SYM_(?:FN_)?ABI\(\s*(\w+)\s*,\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*([^,]+?)\s*,\s*(Required|Optional)\s*\)'
    )
    entries: List[Tuple[str, str, str, str, str]] = []
    for line in path.read_text(encoding="utf-8", errors="ignore").splitlines():
        m = pat_data.match(line)
        if m:
            entries.append(("data", m.group(1), m.group(2), m.group(2), m.group(4)))
            continue
        m = pat_fn.match(line)
        if m:
            entries.append(("fn", m.group(1), m.group(2), m.group(2), m.group(4)))
            continue
        m = pat_abi.match(line)
        if m:
            entries.append(("fn", m.group(1), m.group(2), m.group(3), m.group(5)))
    return entries


def _check_prebuilt_jnilibs(r: Runner, require_gtasa: bool) -> None:
    jni_root = REPO_ROOT / "app/src/main/jniLibs"
    errors: List[str] = []
    total_checked = 0
    prop_present = 0
    prop_missing: List[str] = []

    for abi, required in REPO_JNILIBS.items():
        abi_dir = jni_root / abi
        exp_class, exp_machine = ELF_EXPECTED[abi]
        for lib in required:
            if not (abi_dir / lib).is_file():
                errors.append(f"missing {abi}/{lib}")

        for plib in PROPRIETARY_JNILIBS[abi]:
            if (abi_dir / plib).is_file():
                prop_present += 1
            else:
                prop_missing.append(f"{abi}/{plib}")

        if abi_dir.is_dir():
            for so in sorted(abi_dir.glob("*.so")):
                total_checked += 1
                hdr = so.read_bytes()[:20]
                if len(hdr) < 20 or hdr[:4] != b"\x7fELF":
                    errors.append(f"{abi}/{so.name}: not a valid ELF")
                    continue
                ei_class = hdr[4]
                e_machine = struct.unpack_from("<H", hdr, 18)[0]
                if (ei_class, e_machine) != (exp_class, exp_machine):
                    errors.append(
                        f"{abi}/{so.name}: wrong ELF arch (class={ei_class}, machine={e_machine})"
                    )

    if not errors:
        r.ok("Dual-ABI jniLibs ELF integrity", f"{total_checked} .so files verified")
    else:
        r.fail("Dual-ABI jniLibs ELF integrity", "; ".join(errors))

    # 16KB page-size alignment for arm64 prebuilt libs: core game-path libs must
    # load natively on 16KB kernels (Android 15+/16) without the fragile backcompat
    # mode; optional mod libs are informational only.
    arm64_dir = jni_root / "arm64-v8a"
    if arm64_dir.is_dir():
        bad_core: List[str] = []
        info_mods: List[str] = []
        aligned_count = 0
        for so in sorted(arm64_dir.glob("*.so")):
            aligns = _load_segment_aligns(so)
            if not aligns:
                continue
            if min(aligns) >= 0x4000:
                aligned_count += 1
            elif so.name in ARM64_16K_REQUIRED:
                bad_core.append(f"{so.name} (min LOAD align 0x{min(aligns):x})")
            else:
                info_mods.append(so.name)
        if not bad_core:
            r.ok("arm64 prebuilt jniLibs 16KB page alignment", f"{aligned_count} core libs aligned to 16KB")
        else:
            r.fail("arm64 prebuilt jniLibs 16KB page alignment", "core libs still 4KB-aligned: " + ", ".join(bad_core))
        if info_mods:
            r.info("arm64 optional mod libs 16KB alignment", "4KB-aligned (player-optional, non-core): " + ", ".join(info_mods))

    if prop_present == 0:
        if require_gtasa:
            r.fail(
                "Rockstar proprietary binaries",
                "missing: " + ", ".join(prop_missing) + " (run tools/engine/prepare_gtasa.py)",
            )
        else:
            r.ok("Rockstar proprietary binaries stripped", "not present in clean repo")
    elif not prop_missing:
        r.ok("Rockstar proprietary binaries present", f"{prop_present} files verified")
    elif not require_gtasa and "arm64-v8a/libGTASA.so" not in prop_missing:
        r.warn("Rockstar proprietary binaries (64-bit only)", "missing 32-bit: " + ", ".join(prop_missing))
    else:
        r.fail("Rockstar proprietary binaries incomplete", "missing: " + ", ".join(prop_missing))


def _check_symbols_def(r: Runner, nm_bin: Optional[Path], require_gtasa: bool) -> None:
    if not SYMBOLS_DEF.is_file():
        r.fail("Symbols.def present", "missing app/src/main/cpp/SAMPMOBILE/Game/Engine/Symbols.def")
        return

    entries = _parse_symbols_def(SYMBOLS_DEF)
    seen_names: Set[str] = set()
    dup_names: List[str] = []
    for _, name, _, _, _ in entries:
        if name in seen_names:
            dup_names.append(name)
        seen_names.add(name)
    if dup_names:
        r.fail("Symbols.def uniqueness", "duplicate names: " + ", ".join(dup_names[:10]))
        return

    if not nm_bin:
        r.warn("Symbols.def dual-ABI export verification", "llvm-nm not found; skipped")
        return

    for abi, so_path in SO_GTASA.items():
        if not so_path.is_file():
            if require_gtasa:
                r.fail(f"Symbols.def [{abi}]", f"missing {so_path.relative_to(REPO_ROOT).as_posix()}")
            else:
                r.info(f"Symbols.def [{abi}]", "skipped (local libGTASA.so not extracted)")
            continue

        exports = _load_dynamic_exports(nm_bin, so_path)
        missing: List[str] = []
        mismatches: List[str] = []
        seen_syms: Set[str] = set()
        dup_syms: List[str] = []

        for kind, name, s64, s32, req in entries:
            sym = s64 if abi == "arm64-v8a" else s32
            if sym in seen_syms:
                dup_syms.append(f"{name}->{sym}")
            seen_syms.add(sym)

            if sym not in exports:
                if req == "Required":
                    missing.append(f"{name} ({sym})")
                continue

            nm_type = exports[sym]
            if kind == "fn" and nm_type not in ("T", "W", "t"):
                mismatches.append(f"{name}: expected code, got '{nm_type}'")
            elif kind == "data" and nm_type in ("T", "t"):
                mismatches.append(f"{name}: expected data, got '{nm_type}'")

        if not dup_syms and not missing and not mismatches:
            r.ok(f"Symbols.def [{abi}]", f"{len(entries)} symbols verified against {len(exports)} libGTASA exports")
        else:
            parts = []
            if dup_syms:
                parts.append(f"dup={len(dup_syms)} ({dup_syms[0]})")
            if missing:
                parts.append(f"missing={len(missing)} ({', '.join(missing[:5])})")
            if mismatches:
                parts.append(f"type_mismatch={len(mismatches)} ({', '.join(mismatches[:5])})")
            r.fail(f"Symbols.def [{abi}]", "; ".join(parts))


def _resolve_compiled_libs(apk_path: Optional[Path], tmp_dir: Path) -> Dict[str, Dict[str, Path]]:
    """Locate compiled libSAMPMOBILE.so / libSCAnd.so from APK (preferred) or Gradle intermediates."""
    found: Dict[str, Dict[str, Path]] = {"arm64-v8a": {}, "armeabi-v7a": {}}

    if apk_path and apk_path.is_file():
        try:
            with zipfile.ZipFile(apk_path, "r") as zf:
                for abi in ("arm64-v8a", "armeabi-v7a"):
                    for lib in OWN_LIBS:
                        entry = f"lib/{abi}/{lib}"
                        if entry in zf.namelist():
                            dest = tmp_dir / abi / lib
                            dest.parent.mkdir(parents=True, exist_ok=True)
                            dest.write_bytes(zf.read(entry))
                            found[abi][lib] = dest
        except zipfile.BadZipFile:
            pass

    for abi in ("arm64-v8a", "armeabi-v7a"):
        for lib in OWN_LIBS:
            if lib in found[abi]:
                continue
            for cand in (
                REPO_ROOT / f"build/app/intermediates/stripped_native_libs/debug/stripDebugDebugSymbols/out/lib/{abi}/{lib}",
                REPO_ROOT / f"build/app/intermediates/merged_native_libs/debug/mergeDebugNativeLibs/out/lib/{abi}/{lib}",
            ):
                if cand.is_file():
                    found[abi][lib] = cand
                    break
    return found


def _collect_java_native_methods() -> List[Tuple[str, str, str]]:
    java_root = REPO_ROOT / "app/src/main/java/com/sampmobile"
    native_decl_re = re.compile(r"\bnative\s+[\w<>\[\], ?]+\s+(\w+)\s*\(")
    pkg_re = re.compile(r"^\s*package\s+([\w.]+)\s*;", re.MULTILINE)
    methods: List[Tuple[str, str, str]] = []
    string_lit_re = re.compile(r'"(?:\\.|[^"\\])*"')
    char_lit_re = re.compile(r"'(?:\\.|[^'\\])'")
    for p in sorted(java_root.rglob("*.java")):
        text = p.read_text(encoding="utf-8", errors="ignore")
        text = string_lit_re.sub('""', text)
        text = char_lit_re.sub("''", text)
        pkg_m = pkg_re.search(text)
        if not pkg_m:
            continue
        pkg = pkg_m.group(1)
        cls = p.stem
        for m in native_decl_re.finditer(text):
            method = m.group(1)
            jni_sym = (
                "Java_"
                + pkg.replace("_", "_1").replace(".", "_")
                + "_"
                + cls.replace("_", "_1")
                + "_"
                + method.replace("_", "_1")
            )
            methods.append((f"{pkg}.{cls}.{method}", method, jni_sym))
    return methods


def _check_compiled_binaries_and_jni(
    r: Runner,
    nm_bin: Optional[Path],
    readelf_bin: Optional[Path],
    apk_path: Optional[Path],
) -> None:
    methods = _collect_java_native_methods()
    cpp_root = REPO_ROOT / "app/src/main/cpp/SAMPMOBILE"
    cpp_blob = "\n".join(
        p.read_text(encoding="utf-8", errors="ignore")
        for p in cpp_root.rglob("*")
        if p.is_file() and p.suffix in {".cpp", ".h", ".cc", ".hpp"}
    )

    with tempfile.TemporaryDirectory(prefix="samp_abi_check_") as td:
        compiled = _resolve_compiled_libs(apk_path, Path(td))
        has_any_compiled = any(bool(v) for v in compiled.values())

        if not has_any_compiled or not readelf_bin or not nm_bin:
            # Source-level JNI fallback when compiled .so or NDK tools are absent
            missing = [
                f"{fq} -> {sym}"
                for fq, method, sym in methods
                if sym not in cpp_blob and not ("RegisterNatives" in cpp_blob and f'"{method}"' in cpp_blob)
            ]
            if not missing:
                r.ok("JNI native method bindings (source fallback)", f"{len(methods)} Java native methods verified")
            else:
                r.fail("JNI native method bindings", "; ".join(missing))
            if not has_any_compiled:
                r.info("Compiled .so ELF/DT_NEEDED/TEXTREL audit", "skipped (no built APK or CMake intermediates yet)")
            return

        # 1) DT_NEEDED, TEXTREL, PT_LOAD alignment via llvm-readelf
        textrel_hits: List[str] = []
        bad_needed: List[str] = []
        align_notes: List[str] = []
        audited_count = 0
        arm64_align_audited = 0

        for abi in ("arm64-v8a", "armeabi-v7a"):
            allowed_libs = (
                ANDROID_NDK_PUBLIC_LIBS
                | set(REPO_JNILIBS[abi])
                | set(PROPRIETARY_JNILIBS[abi])
                | set(OWN_LIBS)
            )
            for lib_name, lib_path in sorted(compiled[abi].items()):
                audited_count += 1
                dyn_out = subprocess.check_output(
                    [str(readelf_bin), "-d", str(lib_path)],
                    text=True,
                    errors="ignore",
                )
                if "TEXTREL" in dyn_out:
                    textrel_hits.append(f"{abi}/{lib_name}")

                for needed in re.findall(r"\(NEEDED\)\s+Shared library:\s+\[([^\]]+)\]", dyn_out):
                    if needed not in allowed_libs:
                        bad_needed.append(f"{abi}/{lib_name} -> {needed}")

                # Check PT_LOAD page alignment: project-built arm64 libs must be
                # 16KB-aligned (CMakeLists sets -z max-page-size/common-page-size=16384).
                # A 4KB result means the linker flags regressed or were lost.
                phdr_out = subprocess.check_output(
                    [str(readelf_bin), "-lW", str(lib_path)],
                    text=True,
                    errors="ignore",
                )
                load_aligns = []
                for ln in phdr_out.splitlines():
                    parts = ln.split()
                    if parts and parts[0] == "LOAD":
                        try:
                            load_aligns.append(int(parts[-1], 16))
                        except ValueError:
                            pass
                if load_aligns and abi == "arm64-v8a":
                    arm64_align_audited += 1
                    if min(load_aligns) < 0x4000:
                        align_notes.append(f"{abi}/{lib_name} (min LOAD align 0x{min(load_aligns):x})")

        if not textrel_hits:
            r.ok("Compiled .so zero TEXTREL (Android 6+ requirement)", f"{audited_count} binaries verified")
        else:
            r.fail("Compiled .so zero TEXTREL", "DT_TEXTREL present in: " + ", ".join(textrel_hits))

        if not bad_needed:
            r.ok("Compiled .so DT_NEEDED dependency closure", f"{audited_count} binaries link only NDK-public or bundled libs")
        else:
            r.fail("Compiled .so DT_NEEDED dependency closure", "unbundled/non-NDK libs: " + "; ".join(bad_needed))

        if align_notes:
            r.fail("Android 15+/16 16KB page-size alignment (compiled libs)", "arm64 libs still 4KB-aligned: " + ", ".join(align_notes))
        elif arm64_align_audited:
            r.ok("Android 15+/16 16KB page-size alignment (compiled libs)", f"{arm64_align_audited} arm64 built libs aligned to 16KB")
        else:
            r.info("Android 15+/16 16KB page-size alignment (compiled libs)", "skipped (no arm64 built libs in scope)")

        # 2) Real compiled ELF dynamic JNI symbol verification on BOTH ABIs
        for abi in ("arm64-v8a", "armeabi-v7a"):
            abi_exports: Set[str] = set()
            for lib_path in compiled[abi].values():
                abi_exports.update(_load_dynamic_exports(nm_bin, lib_path).keys())
            if not abi_exports:
                r.warn(f"Compiled JNI exports [{abi}]", "no compiled libSAMPMOBILE.so found")
                continue

            missing_jni: List[str] = []
            for fq, method, jni_sym in methods:
                exact_or_overload = any(s == jni_sym or s.startswith(jni_sym + "__") for s in abi_exports)
                dynamic_reg = (
                    "JNI_OnLoad" in abi_exports
                    and "RegisterNatives" in cpp_blob
                    and f'"{method}"' in cpp_blob
                )
                if not exact_or_overload and not dynamic_reg:
                    missing_jni.append(f"{fq} ({jni_sym})")

            if not missing_jni:
                r.ok(f"Compiled JNI exports [{abi}]", f"{len(methods)} Java native methods matched real ELF exports")
            else:
                r.fail(f"Compiled JNI exports [{abi}]", "; ".join(missing_jni))

        # 3) Android 16+ (SDK >= 36) GlossHook LinkerInit neutralization guard:
        # libGlossHook.a's LinkerInit() (_Z10LinkerInitv) hardcodes api <= 35 and hooks
        # Bionic's do_dlopen, causing an instant SIGSEGV on Android 16+. Verify on both
        # ABIs that libSAMPMOBILE.so wraps _Z10LinkerInitv so zero dynamic relocations or
        # GlossInit instructions target the unwrapped LinkerInit().
        objdump_bin = find_ndk_tool("llvm-objdump")
        linker_wrap_errors: List[str] = []
        linker_wrap_checked = 0
        for abi in ("arm64-v8a", "armeabi-v7a"):
            samp_so = compiled[abi].get("libSAMPMOBILE.so")
            if not samp_so:
                continue
            linker_wrap_checked += 1
            rel_out = subprocess.check_output(
                [str(readelf_bin), "-rW", str(samp_so)],
                text=True,
                errors="ignore",
            )
            if "_Z10LinkerInitv" in rel_out:
                linker_wrap_errors.append(f"{abi}: _Z10LinkerInitv still present in dynamic relocations")
                continue

            if objdump_bin:
                dynsym_out = subprocess.check_output(
                    [str(readelf_bin), "--dyn-syms", "-W", str(samp_so)],
                    text=True,
                    errors="ignore",
                )
                gloss_init_range: Optional[Tuple[int, int]] = None
                linker_init_addr: Optional[int] = None
                for ln in dynsym_out.splitlines():
                    parts = ln.split()
                    if len(parts) < 8:
                        continue
                    sym_name = parts[7].split("@", 1)[0]
                    if sym_name not in ("GlossInit", "_Z10LinkerInitv"):
                        continue
                    try:
                        val = int(parts[1], 16) & ~1
                        sz = int(parts[2], 16) if parts[2].startswith("0x") else int(parts[2])
                    except ValueError:
                        continue
                    if sym_name == "GlossInit" and sz > 0:
                        gloss_init_range = (val, val + sz)
                    elif sym_name == "_Z10LinkerInitv" and val > 0:
                        linker_init_addr = val

                if not gloss_init_range:
                    linker_wrap_errors.append(f"{abi}: GlossInit missing from .dynsym")
                else:
                    dis_out = subprocess.check_output(
                        [
                            str(objdump_bin),
                            "-d",
                            f"--start-address=0x{gloss_init_range[0]:x}",
                            f"--stop-address=0x{gloss_init_range[1]:x}",
                            str(samp_so),
                        ],
                        text=True,
                        errors="ignore",
                    )
                    if "_Z10LinkerInitv" in dis_out and "__wrap__Z10LinkerInitv" not in dis_out:
                        linker_wrap_errors.append(f"{abi}: GlossInit still branches to _Z10LinkerInitv")
                    elif linker_init_addr and f"0x{linker_init_addr:x}" in dis_out:
                        linker_wrap_errors.append(f"{abi}: GlossInit directly calls 0x{linker_init_addr:x} (_Z10LinkerInitv)")

        if linker_wrap_errors:
            r.fail("Android 16+ GlossHook LinkerInit wrap guard", "; ".join(linker_wrap_errors))
        elif linker_wrap_checked:
            # Also verify dual-ABI prebuilt libAML.so never exposes unwrapped GlossHook
            # Bionic linker hooks (LinkerInit / linker_hook / SoinfoFromHandle / GlossHookLinkerFunction).
            aml_forbidden_syms = {
                "_Z10LinkerInitv",
                "_Z16SoinfoFromHandlePv",
                "_Z11linker_hookv",
                "_Z23GlossHookLinkerFunctionPKc20GlossLinkerFuncProxy",
                "_Z23GlossHookLinkerFunctionPKc20GlossLinkerFuncProxyPPvS3_",
            }
            aml_checked = 0
            for abi in ("arm64-v8a", "armeabi-v7a"):
                aml_so = REPO_ROOT / "app/src/main/jniLibs" / abi / "libAML.so"
                if not aml_so.is_file():
                    continue
                aml_checked += 1
                aml_exports = set(_load_dynamic_exports(nm_bin, aml_so).keys())
                leaked = sorted(aml_forbidden_syms & aml_exports)
                if leaked:
                    linker_wrap_errors.append(f"libAML.so [{abi}] still exports Bionic linker hooks: {', '.join(leaked)}")
                aml_rel = subprocess.check_output(
                    [str(readelf_bin), "-rW", str(aml_so)],
                    text=True,
                    errors="ignore",
                )
                for bad_sym in aml_forbidden_syms:
                    if bad_sym in aml_rel:
                        linker_wrap_errors.append(f"libAML.so [{abi}] still relocates {bad_sym}")

            if linker_wrap_errors:
                r.fail("Android 16+ GlossHook LinkerInit wrap guard", "; ".join(linker_wrap_errors))
            else:
                r.ok(
                    "Android 16+ GlossHook LinkerInit wrap guard",
                    f"libSAMPMOBILE.so ({linker_wrap_checked} ABIs) + libAML.so ({aml_checked} ABIs) verified free of Bionic linker hooks",
                )

        # Verify arm64 libGTASA.so ReallocAndFixupSuperBlock patch targets match exact original instructions
        gtasa_arm64 = REPO_ROOT / "app/src/main/jniLibs/arm64-v8a/libGTASA.so"
        if gtasa_arm64.is_file():
            import struct

            gtasa_bytes = gtasa_arm64.read_bytes()
            expected_insns = (
                (0x278E50, 0x8B29C108, "add x8, x8, w9, sxtw (embeddedPacket)"),
                (0x278E60, 0x8B29C108, "add x8, x8, w9, sxtw (inputRequirements)"),
                (0x278E70, 0x93407D29, "sxtw x9, w9 (nodes[] loop delta)"),
            )
            insn_errors: List[str] = []
            for off, exp, desc in expected_insns:
                if off + 4 > len(gtasa_bytes):
                    insn_errors.append(f"0x{off:X} out of bounds")
                    continue
                actual = struct.unpack_from("<I", gtasa_bytes, off)[0]
                if actual != exp:
                    insn_errors.append(f"0x{off:X} ({desc}): got 0x{actual:08X}, expected 0x{exp:08X}")
            if insn_errors:
                r.fail("arm64 RxPipeline SuperBlock 64-bit fixup targets", "; ".join(insn_errors))
            else:
                r.ok(
                    "arm64 RxPipeline SuperBlock 64-bit fixup targets",
                    "3 ReallocAndFixupSuperBlock instruction offsets verified in libGTASA.so",
                )


def _check_got_relocations(r: Runner, readelf_bin: Optional[Path], require_gtasa: bool) -> None:
    """Verify Addr.h hardcoded GOT redirection offsets match real ELF GLOB_DAT relocations on both ABIs."""
    addr_h = REPO_ROOT / "app/src/main/cpp/SAMPMOBILE/Addr.h"
    if not addr_h.is_file():
        r.fail("Addr.h GOT relocation audit", "missing Addr.h")
        return
    if not readelf_bin:
        r.warn("Addr.h GOT relocation audit", "llvm-readelf not found; skipped")
        return

    text = addr_h.read_text(encoding="utf-8", errors="ignore")
    # Match: static constexpr uintptr_t <NAME> = !VER_x32 ? 0x<ARM64> : 0x<ARM32>;
    got_specs = [
        ("GOT_CModelInfo_ms_modelInfoPtrs", "_ZN10CModelInfo16ms_modelInfoPtrsE"),
        ("GOT_CStreaming_ms_aInfoForModel", "_ZN10CStreaming16ms_aInfoForModelE"),
        ("_ZN6CWorld7PlayersE_ptr", "_ZN6CWorld7PlayersE"),
    ]
    parsed_addrs: Dict[str, Tuple[int, int]] = {}
    for const_name, sym_name in got_specs:
        m = re.search(
            rf"{re.escape(const_name)}\s*=\s*!VER_x32\s*\?\s*0x([0-9A-Fa-f]+)\s*:\s*0x([0-9A-Fa-f]+)",
            text,
        )
        if not m:
            r.fail("Addr.h GOT relocation audit", f"could not parse {const_name} in Addr.h")
            return
        parsed_addrs[sym_name] = (int(m.group(1), 16), int(m.group(2), 16))

    expected_reloc_type = {"arm64-v8a": "R_AARCH64_GLOB_DAT", "armeabi-v7a": "R_ARM_GLOB_DAT"}
    for abi, so_path in SO_GTASA.items():
        if not so_path.is_file():
            if require_gtasa:
                r.fail(f"GOT relocation audit [{abi}]", f"missing {so_path.relative_to(REPO_ROOT).as_posix()}")
            else:
                r.info(f"GOT relocation audit [{abi}]", "skipped (local libGTASA.so not extracted)")
            continue

        rel_out = subprocess.check_output([str(readelf_bin), "-rW", str(so_path)], text=True, errors="ignore")
        sym_relocs: Dict[str, List[Tuple[int, str]]] = {s: [] for _, s in got_specs}
        for line in rel_out.splitlines():
            parts = line.split()
            if len(parts) < 5:
                continue
            sym = parts[4].split("@", 1)[0]
            if sym in sym_relocs:
                try:
                    off = int(parts[0], 16)
                except ValueError:
                    continue
                sym_relocs[sym].append((off, parts[2]))

        errors: List[str] = []
        want_type = expected_reloc_type[abi]
        for const_name, sym in got_specs:
            want_off = parsed_addrs[sym][0] if abi == "arm64-v8a" else parsed_addrs[sym][1]
            hits = sym_relocs[sym]
            got_hits = [(o, t) for (o, t) in hits if t == want_type]
            non_got = [(o, t) for (o, t) in hits if t != want_type]
            if not any(o == want_off for (o, _) in got_hits):
                actual = ", ".join(f"0x{o:x}({t})" for o, t in hits) or "none"
                errors.append(f"{const_name}: Addr.h=0x{want_off:x} != ELF [{actual}]")
            if non_got:
                extra = ", ".join(f"0x{o:x}({t})" for o, t in non_got)
                errors.append(f"{const_name}: unexpected non-GOT reloc(s) [{extra}]")

        if not errors:
            r.ok(f"GOT relocation audit [{abi}]", f"{len(got_specs)} relocated table GOT slots verified (zero non-GOT relocs)")
        else:
            r.fail(f"GOT relocation audit [{abi}]", "; ".join(errors))


def _strip_cpp_comments(src: str) -> str:
    return re.sub(r"//[^\n]*|/\*.*?\*/", " ", src, flags=re.DOTALL)


def _sign_ext(val: int, bits: int) -> int:
    sign_bit = 1 << (bits - 1)
    return (val & (sign_bit - 1)) - (val & sign_bit)


def _load_elf_pt_loads(data: bytes) -> List[Tuple[int, int, int]]:
    if len(data) < 0x40 or data[:4] != b"\x7fELF":
        return []
    is64 = data[4] == 2
    endian = "<" if data[5] == 1 else ">"
    if is64:
        e_phoff = struct.unpack_from(endian + "Q", data, 0x20)[0]
        e_phentsize = struct.unpack_from(endian + "H", data, 0x36)[0]
        e_phnum = struct.unpack_from(endian + "H", data, 0x38)[0]
    else:
        e_phoff = struct.unpack_from(endian + "I", data, 0x1C)[0]
        e_phentsize = struct.unpack_from(endian + "H", data, 0x2A)[0]
        e_phnum = struct.unpack_from(endian + "H", data, 0x2C)[0]
    segs: List[Tuple[int, int, int]] = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        if off + e_phentsize > len(data):
            break
        if struct.unpack_from(endian + "I", data, off)[0] != 1:
            continue
        if is64:
            p_offset = struct.unpack_from(endian + "Q", data, off + 0x08)[0]
            p_vaddr = struct.unpack_from(endian + "Q", data, off + 0x10)[0]
            p_filesz = struct.unpack_from(endian + "Q", data, off + 0x20)[0]
        else:
            p_offset = struct.unpack_from(endian + "I", data, off + 0x04)[0]
            p_vaddr = struct.unpack_from(endian + "I", data, off + 0x08)[0]
            p_filesz = struct.unpack_from(endian + "I", data, off + 0x10)[0]
        segs.append((p_vaddr, p_offset, p_filesz))
    return segs


def _vaddr_to_offset(segs: List[Tuple[int, int, int]], vaddr: int) -> Optional[int]:
    for p_vaddr, p_offset, p_filesz in segs:
        if p_vaddr <= vaddr < p_vaddr + p_filesz:
            return p_offset + (vaddr - p_vaddr)
    return None


def _check_hook_trampoline_backjumps(r: Runner, nm_bin: Optional[Path], require_gtasa: bool) -> None:
    """Guard against GlossHook SIGILL crashes when an inline-hooked libGTASA.so function
    contains a mid-body backward branch into the overwritten 8-16B inline-hook header
    AND the C++ hook invokes its original trampoline (e.g. CPad::GetLookBehindForPed).
    """
    if not SYMBOLS_DEF.is_file() or not nm_bin:
        return

    sym_map: Dict[str, Tuple[str, str]] = {}
    for kind, sym_id, arm64_name, arm32_name, _req in _parse_symbols_def(SYMBOLS_DEF):
        if kind == "fn":
            sym_map[sym_id] = (arm64_name, arm32_name)

    cpp_root = REPO_ROOT / "app/src/main/cpp/SAMPMOBILE"
    cleaned_sources: List[str] = []
    reg_hooks: List[Tuple[str, str]] = []
    pat_reg = re.compile(r"\bREG_HOOK\s*\(\s*\w+\s*,\s*(\w+)\s*,\s*(\w+)\s*,")
    pat_strip_macros = re.compile(r"\b(?:DECL_HOOK|REG_HOOK)\s*\([^)]*\)")

    for src_file in sorted(cpp_root.rglob("*")):
        if src_file.suffix not in {".cpp", ".h", ".hpp", ".inc"} or not src_file.is_file():
            continue
        clean = _strip_cpp_comments(src_file.read_text(encoding="utf-8", errors="ignore"))
        for m in pat_reg.finditer(clean):
            reg_hooks.append((m.group(1), m.group(2)))
        cleaned_sources.append(pat_strip_macros.sub(" ", clean))

    merged_code = "\n".join(cleaned_sources)
    active_trampoline_hooks: List[Tuple[str, str]] = []
    seen_pairs: Set[Tuple[str, str]] = set()
    for sym_id, hook_fn in reg_hooks:
        if (sym_id, hook_fn) in seen_pairs or sym_id not in sym_map:
            continue
        seen_pairs.add((sym_id, hook_fn))
        if re.search(rf"\b{re.escape(hook_fn)}\s*\(", merged_code):
            active_trampoline_hooks.append((sym_id, hook_fn))

    for abi, so_path in SO_GTASA.items():
        if not so_path.is_file():
            if require_gtasa:
                r.fail(f"Inline-hook back-jump guard [{abi}]", f"missing {so_path.relative_to(REPO_ROOT).as_posix()}")
            else:
                r.info(f"Inline-hook back-jump guard [{abi}]", "skipped (local libGTASA.so not extracted)")
            continue

        nm_out = subprocess.check_output(
            [str(nm_bin), "-D", "--defined-only", "--print-size", str(so_path)],
            text=True,
            errors="ignore",
        )
        elf_syms: Dict[str, Tuple[int, int]] = {}
        for line in nm_out.splitlines():
            parts = line.split()
            if len(parts) >= 4:
                try:
                    elf_syms[parts[3]] = (int(parts[0], 16), int(parts[1], 16))
                except ValueError:
                    continue

        data = so_path.read_bytes()
        segs = _load_elf_pt_loads(data)
        hazards: List[str] = []
        audited = 0

        for sym_id, hook_fn in active_trampoline_hooks:
            mangled = sym_map[sym_id][0] if abi == "arm64-v8a" else sym_map[sym_id][1]
            info = elf_syms.get(mangled)
            if not info:
                continue
            st_val, st_size = info
            if st_size == 0:
                continue
            func_va = st_val & ~1 if abi == "armeabi-v7a" else st_val
            file_off = _vaddr_to_offset(segs, func_va)
            if file_off is None or file_off + st_size > len(data):
                continue
            audited += 1

            if abi == "arm64-v8a":
                if st_size < 16:
                    continue
                tramp_len = 16
                for pos in range(tramp_len, st_size - 3, 4):
                    insn = struct.unpack_from("<I", data, file_off + pos)[0]
                    pc = func_va + pos
                    target: Optional[int] = None
                    if (insn & 0x7C000000) == 0x14000000:  # B / BL
                        target = pc + _sign_ext(insn & 0x03FFFFFF, 26) * 4
                    elif (insn & 0xFF000010) == 0x54000000:  # B.cond
                        target = pc + _sign_ext((insn >> 5) & 0x7FFFF, 19) * 4
                    elif (insn & 0x7E000000) == 0x34000000:  # CBZ / CBNZ
                        target = pc + _sign_ext((insn >> 5) & 0x7FFFF, 19) * 4
                    elif (insn & 0x7E000000) == 0x36000000:  # TBZ / TBNZ
                        target = pc + _sign_ext((insn >> 5) & 0x3FFF, 14) * 4
                    if target is not None and func_va < target < func_va + tramp_len:
                        hazards.append(
                            f"{sym_id} ({hook_fn}): +0x{pos:x} jumps into 16B hook header at +0x{target - func_va:x}"
                        )
            else:
                is_thumb = (st_val & 1) != 0
                if not is_thumb or st_size < 8:
                    continue
                min_patch = 10 if (func_va & 2) else 8
                pos = 0
                while pos < min_patch and pos + 2 <= st_size:
                    hw = struct.unpack_from("<H", data, file_off + pos)[0]
                    pos += 4 if hw >= 0xE800 else 2
                tramp_len = pos
                while pos + 2 <= st_size:
                    hw1 = struct.unpack_from("<H", data, file_off + pos)[0]
                    pc = func_va + pos + 4
                    target = None
                    if hw1 < 0xE800:
                        if (hw1 & 0xF000) == 0xD000 and (hw1 & 0x0E00) != 0x0E00:  # B<cc>.N
                            target = pc + _sign_ext(hw1 & 0xFF, 8) * 2
                        elif (hw1 & 0xF800) == 0xE000:  # B.N
                            target = pc + _sign_ext(hw1 & 0x7FF, 11) * 2
                        step = 2
                    else:
                        if pos + 4 > st_size:
                            break
                        hw2 = struct.unpack_from("<H", data, file_off + pos + 2)[0]
                        if (hw1 & 0xF800) == 0xF000 and (hw2 & 0xD000) == 0x8000 and ((hw1 >> 6) & 0xF) < 14:
                            s = (hw1 >> 10) & 1
                            j1 = (hw2 >> 13) & 1
                            j2 = (hw2 >> 11) & 1
                            raw20 = (s << 19) | (j2 << 18) | (j1 << 17) | ((hw1 & 0x3F) << 11) | (hw2 & 0x7FF)
                            target = pc + _sign_ext(raw20, 20) * 2
                        elif (hw1 & 0xF800) == 0xF000 and (hw2 & 0xD000) == 0x9000:
                            s = (hw1 >> 10) & 1
                            j1 = (hw2 >> 13) & 1
                            j2 = (hw2 >> 11) & 1
                            i1 = (~(j1 ^ s)) & 1
                            i2 = (~(j2 ^ s)) & 1
                            raw24 = (s << 23) | (i1 << 22) | (i2 << 21) | ((hw1 & 0x3FF) << 11) | (hw2 & 0x7FF)
                            target = pc + _sign_ext(raw24, 24) * 2
                        step = 4
                    if target is not None and func_va < target < func_va + tramp_len:
                        hazards.append(
                            f"{sym_id} ({hook_fn}): +0x{pos:x} jumps into {tramp_len}B Thumb hook header at +0x{target - func_va:x}"
                        )
                    pos += step

        if hazards:
            r.fail(f"Inline-hook back-jump guard [{abi}]", "; ".join(hazards))
        else:
            r.ok(
                f"Inline-hook back-jump guard [{abi}]",
                f"{audited} trampoline-calling REG_HOOK targets verified free of mid-header back-jumps",
            )


def run_binary_abi_checks(
    r: Runner,
    require_gtasa: bool = False,
    apk_path: Optional[Path] = None,
) -> None:
    r.section("Stage 3: Binary ELF, Dual-ABI Symbols & Real JNI Exports")
    nm_bin = find_ndk_tool("llvm-nm")
    readelf_bin = find_ndk_tool("llvm-readelf")

    _check_prebuilt_jnilibs(r, require_gtasa=require_gtasa)
    _check_symbols_def(r, nm_bin=nm_bin, require_gtasa=require_gtasa)
    _check_got_relocations(r, readelf_bin=readelf_bin, require_gtasa=require_gtasa)
    _check_hook_trampoline_backjumps(r, nm_bin=nm_bin, require_gtasa=require_gtasa)
    _check_compiled_binaries_and_jni(r, nm_bin=nm_bin, readelf_bin=readelf_bin, apk_path=apk_path)
