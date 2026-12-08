"""Build and verify skeletal link compositions without LTO."""

import argparse
import gzip
import math
from pathlib import Path
import re
import shutil
import subprocess


TARGETS = (
    "skeletal_none",
    "skeletal_cpu",
    "skeletal_cpu_render",
    "skeletal_baked_render",
    "skeletal_full",
)


def run(args):
    result = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if result.returncode:
        raise RuntimeError(result.stdout + result.stderr)
    return result.stdout


def gzip_size(path: Path) -> int:
    return len(gzip.compress(path.read_bytes(), compresslevel=9))


def normalize_symbol(sym: str) -> str:
    # Strip Windows DLL import prefix (__imp_) and Mach-O / 32-bit COFF leading underscore.
    if sym.startswith("__imp_"):
        sym = sym[6:]
    if sym.startswith("_") and not sym.startswith("__"):
        sym = sym[1:]
    return sym


def undef_symbols(nm: str, archive: str) -> set[str]:
    # --no-llvm-bc enforces binary-level no-LTO (llvm-nm refuses LLVM bitcode objects).
    out = run([nm, "--no-llvm-bc", "--undefined-only", "--extern-only", archive])
    syms = set()
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[0] in ("U", "w"):
            syms.add(normalize_symbol(parts[-1]))
    return syms


def symbols_by_member(nm: str, archive: str, defined: bool) -> dict[str, set[str]]:
    flag = "--defined-only" if defined else "--undefined-only"
    out = run([nm, "--no-llvm-bc", flag, "--extern-only", archive])
    members: dict[str, set[str]] = {}
    current = None
    for line in out.splitlines():
        stripped = line.strip()
        if stripped.endswith(":"):
            name = Path(stripped[:-1]).name
            current = name.split(".", 1)[0]
            members.setdefault(current, set())
            continue
        if current is None:
            continue
        parts = stripped.split()
        if defined:
            if len(parts) >= 3 and parts[1] not in ("U", "w"):
                members[current].add(normalize_symbol(parts[-1]))
        elif len(parts) >= 2 and parts[0] in ("U", "w"):
            members[current].add(normalize_symbol(parts[-1]))
    return members


def undef_symbols_by_member(nm: str, archive: str) -> dict[str, set[str]]:
    return symbols_by_member(nm, archive, defined=False)


def defined_symbols_by_member(nm: str, archive: str) -> dict[str, set[str]]:
    return symbols_by_member(nm, archive, defined=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path)
    parser.add_argument("--nm", default=shutil.which("llvm-nm"))
    parser.add_argument("--node", default=shutil.which("node"))
    args = parser.parse_args()
    build = args.build_dir.resolve()
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    assert not re.search(r"^CMAKE_INTERPROCEDURAL_OPTIMIZATION(?:_[A-Z0-9_]+)?:\w+=(?:ON|TRUE|1|YES)\s*$", cache, re.M | re.I), "composition checks must run without LTO"
    lto_flag = re.compile(r"(?:^|[\s=;,])-flto(?:=[^\s;]+)?(?=[\s;]|$)", re.M)
    assert not lto_flag.search(cache), "composition checks must run without LTO"
    ninja_file = build / "build.ninja"
    if ninja_file.is_file():
        assert not lto_flag.search(ninja_file.read_text(encoding="utf-8")), "composition checks must run without LTO"
    run(["cmake", "--build", str(build), "--target", *TARGETS])
    executables = (build / "skeletal/executables.txt").read_text(encoding="utf-8").splitlines()
    assert len(executables) == len(TARGETS), executables

    sizes = {}
    for target, executable in zip(TARGETS, executables):
        wasm = Path(executable).suffix == ".js"
        if wasm:
            assert args.node, "Node is required to execute WASM witnesses"
        command = [args.node, executable] if wasm else [executable]
        values = []
        for extra in ([], ["second-time"]):
            output = run(command + extra)
            match = re.search(r"^skeletal-composition (\S+)$", output, re.M)
            assert match, output
            values.append(float(match[1]))
        assert all(math.isfinite(v) for v in values), values
        assert values[0] != values[1], (target, values)

        if wasm:
            paths = (build / "skeletal/out" / (target + ".paths")).read_text(encoding="utf-8").splitlines()
            assert paths[0] == executable and len(paths) == 3
            wasm_path = Path(paths[1])
            names = {line.split(":", 1)[1] for line in Path(paths[2]).read_text(encoding="utf-8").splitlines() if ":" in line}
            motion_api = {
                "nt_skeletal_root_motion_sample",
                "nt_skeletal_root_motion_delta",
                "nt_skeletal_events_begin",
                "nt_skeletal_events_next",
            }
            assert not (motion_api & names), (target, sorted(motion_api & names))
            map_path = build / "skeletal/out" / f"{target}.map"
            assert map_path.exists(), f"missing linker map: {map_path}"
            assert "nt_skeletal_motion.c.o" not in map_path.read_text(encoding="utf-8"), (target, "pulled nt_skeletal_motion.c.o")
            if target == "skeletal_none":
                assert "nt_mesh_renderer_draw_list" in names, "positive control missing from skeletal_none"
                forbidden = [n for n in names if n.startswith(("nt_skeletal", "nt_skin_", "nt_skinned_")) or n == "nt_mesh_renderer_draw_skinned"]
                assert not forbidden, forbidden
            elif target == "skeletal_cpu":
                assert {"nt_skeletal_sample", "nt_skeletal_fk", "nt_skeletal_mix", "nt_skin_palette_build"} <= names
                forbidden = [
                    n
                    for n in names
                    if n.startswith(("nt_resource_", "nt_gfx_", "nt_mesh_renderer_", "nt_skeletal_assets_", "nt_skeletal_gpu_", "nt_skeletal_bank_"))
                ]
                assert not forbidden, forbidden
            elif target == "skeletal_cpu_render":
                assert {
                    "nt_skeletal_sample",
                    "nt_skeletal_fk",
                    "nt_skeletal_gpu_flush",
                    "nt_skeletal_gpu_restore_gpu",
                    "nt_skeletal_assets_activate_clip",
                    "nt_skeletal_assets_deactivate",
                    "nt_skeletal_assets_skeleton",
                    "nt_skeletal_assets_clip",
                    "nt_mesh_renderer_draw_skinned",
                } <= names
                assert not any(n.startswith("nt_skeletal_bank_") for n in names)
            elif target == "skeletal_baked_render":
                assert {"nt_skeletal_bank_bake", "nt_skeletal_bank_lookup", "nt_mesh_renderer_draw_skinned"} <= names
                assert not any(n.startswith(("nt_skeletal_gpu_", "nt_skeletal_assets_")) for n in names)
                assert not ({"nt_skeletal_mix", "nt_skeletal_override", "nt_skeletal_clip_decode"} & names), sorted({"nt_skeletal_mix", "nt_skeletal_override", "nt_skeletal_clip_decode"} & names)
            elif target == "skeletal_full":
                assert {
                    "nt_skeletal_sample",
                    "nt_skeletal_gpu_flush",
                    "nt_skeletal_gpu_restore_gpu",
                    "nt_skeletal_bank_bake",
                    "nt_skeletal_assets_activate_clip",
                    "nt_skeletal_assets_deactivate",
                    "nt_skeletal_assets_skeleton",
                    "nt_skeletal_assets_clip",
                    "nt_mesh_renderer_draw_skinned",
                } <= names

            raw_sz = wasm_path.stat().st_size
            gz_sz = gzip_size(wasm_path)
            sizes[target] = (raw_sz, gz_sz, Path(paths[0]).stat().st_size)
            print(f"{target}: wasm={raw_sz} wasm.gz={gz_sz} js={sizes[target][2]} checksum={values}")
        else:
            print(f"{target}: checksum={values}")

    if sizes:
        base_raw, base_gz, _ = sizes["skeletal_none"]
        for target in ("skeletal_cpu_render", "skeletal_baked_render", "skeletal_full"):
            r, g, _ = sizes[target]
            print(f"delta {target} - skeletal_none: wasm={r - base_raw:+d} B  wasm.gz={g - base_gz:+d} B")

    assert args.nm, "llvm-nm is required for archive dependency checks"
    archives = (build / "skeletal/archives.txt").read_text(encoding="utf-8").splitlines()
    assert len(archives) == 4, archives
    skel_members = undef_symbols_by_member(args.nm, archives[0])
    skel_defs_by_member = defined_symbols_by_member(args.nm, archives[0])
    assert {"nt_skeletal", "nt_skeletal_motion"} <= set(skel_members), skel_members
    assert {"nt_skeletal", "nt_skeletal_motion"} <= set(skel_defs_by_member), skel_defs_by_member
    motion_api = {
        "nt_skeletal_root_motion_sample",
        "nt_skeletal_root_motion_delta",
        "nt_skeletal_events_begin",
        "nt_skeletal_events_next",
    }
    assert motion_api <= skel_defs_by_member["nt_skeletal_motion"], sorted(motion_api - skel_defs_by_member["nt_skeletal_motion"])
    assert not (skel_members["nt_skeletal"] & skel_defs_by_member["nt_skeletal_motion"]), sorted(
        skel_members["nt_skeletal"] & skel_defs_by_member["nt_skeletal_motion"]
    )
    assert not (skel_members["nt_skeletal_motion"] & skel_defs_by_member["nt_skeletal"]), sorted(
        skel_members["nt_skeletal_motion"] & skel_defs_by_member["nt_skeletal"]
    )
    skel_refs = undef_symbols(args.nm, archives[0])
    gpu_members = undef_symbols_by_member(args.nm, archives[1])
    gpu_defs_by_member = defined_symbols_by_member(args.nm, archives[1])
    assert {"nt_skeletal_gpu", "nt_skeletal_bank"} <= set(gpu_members), gpu_members
    assert {"nt_skeletal_gpu", "nt_skeletal_bank"} <= set(gpu_defs_by_member), gpu_defs_by_member
    gpu_refs = gpu_members["nt_skeletal_gpu"]
    bank_refs = gpu_members["nt_skeletal_bank"]
    gpu_defs = gpu_defs_by_member["nt_skeletal_gpu"]
    bank_defs = gpu_defs_by_member["nt_skeletal_bank"]
    assert not (gpu_refs & bank_defs), sorted(gpu_refs & bank_defs)
    assert not (bank_refs & gpu_defs), sorted(bank_refs & gpu_defs)
    assert not (bank_refs & skel_defs_by_member["nt_skeletal_motion"]), sorted(bank_refs & skel_defs_by_member["nt_skeletal_motion"])
    mesh_members = undef_symbols_by_member(args.nm, archives[2])
    mesh_defs_by_member = defined_symbols_by_member(args.nm, archives[2])
    assert {"nt_mesh_renderer", "nt_mesh_renderer_draw_skinned"} <= set(mesh_members), mesh_members
    assert {"nt_mesh_renderer", "nt_mesh_renderer_draw_skinned"} <= set(mesh_defs_by_member), mesh_defs_by_member
    assert not (mesh_members["nt_mesh_renderer"] & mesh_defs_by_member["nt_mesh_renderer_draw_skinned"]), sorted(
        mesh_members["nt_mesh_renderer"] & mesh_defs_by_member["nt_mesh_renderer_draw_skinned"]
    )
    mesh_refs = undef_symbols(args.nm, archives[2])
    assets_refs = undef_symbols(args.nm, archives[3])
    # Positive controls: each archive/member must report expected external references.
    assert {"nt_hash64_init", "nt_hash64_update", "nt_hash64_finish"} <= skel_refs, skel_refs
    assert "nt_gfx_make_texture" in bank_refs, bank_refs
    assert "nt_gfx_update_texture" in gpu_refs, gpu_refs
    assert "nt_gfx_draw_indexed_instanced" in mesh_refs, mesh_refs
    assert "nt_skeletal_clip_decode" in assets_refs, assets_refs
    # Negative isolation boundaries.
    bank_forbidden_libm = {"sqrt", "sqrtf", "sin", "sinf", "cos", "cosf", "floor", "floorf", "ceil", "ceilf", "fabs", "fabsf", "fmod", "fmodf"}
    hot_forbidden_heap = {"malloc", "calloc", "realloc", "free", "aligned_alloc"}
    assert not (skel_refs & hot_forbidden_heap), sorted(skel_refs & hot_forbidden_heap)
    assert not (mesh_refs & hot_forbidden_heap), sorted(mesh_refs & hot_forbidden_heap)
    assert not any(
        s == "g_nt_gfx"
        or s.startswith(
            (
                "nt_resource_",
                "nt_gfx_",
                "nt_log_",
                "nt_material_",
                "nt_entity_",
                "nt_comp_storage_",
                "nt_pool_",
                "nt_mesh_renderer_",
                "nt_skeletal_assets_",
                "nt_skeletal_gpu_",
                "nt_skeletal_bank_",
            )
        )
        for s in skel_refs
    ), skel_refs
    assert not any(
        s.startswith(("nt_resource_", "nt_mesh_renderer_", "nt_skeletal_assets_", "nt_skeletal_gpu_"))
        or s in ("nt_skeletal_mix", "nt_skeletal_override", "nt_skeletal_clip_decode", "nt_skeletal_rig_compat_id", "nt_hash64", "nt_hash64_init")
        or s in bank_forbidden_libm
        for s in bank_refs
    ), bank_refs
    assert not any(s.startswith(("nt_skeletal_", "nt_skin_", "nt_skinned_", "nt_hash")) for s in mesh_refs), mesh_refs
    mesh_defs = run([args.nm, "--no-llvm-bc", "--defined-only", "--extern-only", archives[2]])
    assert not re.search(r"\b_?(?:nt_skeletal_|nt_skin_comp_|nt_skinned_mesh_renderer_)", mesh_defs), mesh_defs
    assert not any(
        s.startswith(("nt_skeletal_bank_", "nt_skeletal_assets_", "nt_resource_", "nt_skeletal_", "nt_skin_palette_", "nt_hash")) or s in bank_forbidden_libm
        for s in gpu_refs
    ), gpu_refs
    assert not (assets_refs & skel_defs_by_member["nt_skeletal_motion"]), sorted(assets_refs & skel_defs_by_member["nt_skeletal_motion"])
    assert not any(
        s == "g_nt_gfx" or s.startswith(("nt_gfx_", "nt_log_", "nt_skeletal_gpu_", "nt_skeletal_bank_"))
        for s in assets_refs
    ), assets_refs
    if sizes:
        print("PASS: skeletal link compositions, WASM symbol isolation, and archive boundaries verified")
    else:
        print("PASS: skeletal link compositions executed and archive boundaries verified (WASM symbol map checks run in wasm-release)")


if __name__ == "__main__":
    main()
