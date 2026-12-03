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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path)
    parser.add_argument("--nm", default=shutil.which("llvm-nm"))
    parser.add_argument("--node", default=shutil.which("node"))
    args = parser.parse_args()
    build = args.build_dir.resolve()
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
            if target == "skeletal_none":
                assert "nt_mesh_renderer_draw_list" in names, "positive control missing from skeletal_none"
                assert not any(n.startswith(("nt_skeletal", "nt_skin_")) for n in names), [n for n in names if n.startswith(("nt_skeletal", "nt_skin_"))]
                assert "nt_mesh_renderer_draw_list_skinned" not in names
            elif target == "skeletal_cpu":
                assert {"nt_skeletal_sample", "nt_skeletal_fk", "nt_skeletal_mix", "nt_skin_palette_build"} <= names
                assert not any(n.startswith(("nt_resource_", "nt_gfx_", "nt_skeletal_assets_", "nt_skeletal_gpu_", "nt_skeletal_bank_", "nt_skin_comp_")) for n in names)
            elif target == "skeletal_cpu_render":
                assert {"nt_skeletal_sample", "nt_skeletal_fk", "nt_skeletal_gpu_flush", "nt_skeletal_assets_activate_clip", "nt_mesh_renderer_draw_list_skinned"} <= names
                assert not any(n.startswith("nt_skeletal_bank_") for n in names)
            elif target == "skeletal_baked_render":
                assert {"nt_skeletal_bank_bake", "nt_skeletal_bank_lookup", "nt_mesh_renderer_draw_list_skinned"} <= names
                assert not any(n.startswith(("nt_skeletal_gpu_", "nt_skeletal_assets_")) for n in names)
                assert not ({"nt_skeletal_mix", "nt_skeletal_override", "nt_skeletal_clip_decode"} & names), sorted({"nt_skeletal_mix", "nt_skeletal_override", "nt_skeletal_clip_decode"} & names)
            elif target == "skeletal_full":
                assert {"nt_skeletal_sample", "nt_skeletal_gpu_flush", "nt_skeletal_bank_bake", "nt_skeletal_assets_activate_clip", "nt_mesh_renderer_draw_list_skinned"} <= names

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
    assert len(archives) == 6, archives
    skel_refs = run([args.nm, "--undefined-only", "--extern-only", archives[0]])
    bank_refs = run([args.nm, "--undefined-only", "--extern-only", archives[1]])
    mesh_refs = run([args.nm, "--undefined-only", "--extern-only", archives[2]])
    skin_comp_refs = run([args.nm, "--undefined-only", "--extern-only", archives[3]])
    gpu_refs = run([args.nm, "--undefined-only", "--extern-only", archives[4]])
    skinned_mesh_refs = run([args.nm, "--undefined-only", "--extern-only", archives[5]])
    # Positive controls: each archive must report expected external references.
    assert "nt_hash64" in skel_refs, skel_refs
    assert "nt_gfx_make_texture" in bank_refs, bank_refs
    assert "nt_gfx_draw_indexed" in mesh_refs, mesh_refs
    assert "nt_comp_storage_" in skin_comp_refs, skin_comp_refs
    assert "nt_gfx_update_texture" in gpu_refs, gpu_refs
    assert "nt_skin_comp_" in skinned_mesh_refs, skinned_mesh_refs
    # Negative isolation boundaries.
    assert not any(tok in skel_refs for tok in ("nt_resource_", "nt_gfx_", "nt_skeletal_assets_", "nt_skeletal_gpu_", "nt_skeletal_bank_")), skel_refs
    assert not any(tok in bank_refs for tok in ("nt_resource_", "nt_skeletal_assets_", "nt_skeletal_gpu_", "sqrtf", "sinf", "cosf")), bank_refs
    assert not any(tok in mesh_refs for tok in ("nt_skeletal_", "nt_skin_")), mesh_refs
    assert not any(tok in skin_comp_refs for tok in ("nt_skeletal_gpu_", "nt_skeletal_bank_", "nt_skeletal_assets_", "nt_resource_")), skin_comp_refs
    assert not any(tok in gpu_refs for tok in ("nt_skeletal_bank_", "nt_skeletal_assets_", "nt_resource_")), gpu_refs
    assert not any(tok in skinned_mesh_refs for tok in ("nt_skeletal_gpu_", "nt_skeletal_bank_", "nt_skeletal_assets_")), skinned_mesh_refs
    if sizes:
        print("PASS: skeletal link compositions, WASM symbol isolation, and archive boundaries verified")
    else:
        print("PASS: skeletal link compositions executed and archive boundaries verified (WASM symbol map checks run in wasm-release)")


if __name__ == "__main__":
    main()
