# Skeletal showcase: sources and credits

## Khronos glTF Sample Assets — Fox

- Local file: `raw/Fox.glb` (unmodified upstream binary from [KhronosGroup/glTF-Sample-Assets](https://github.com/KhronosGroup/glTF-Sample-Assets), `Models/Fox/glTF-Binary/Fox.glb`).
- Rights holders:
  - Model: PixelMannen, CC0 1.0 Universal.
  - Rigging & Animation: tomkranis, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).
  - glTF conversion: `@AsoboStudio` and `@scurest`, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).
- Redistributed as a whole under CC BY 4.0. See [licenses/Fox-LICENSE.txt](licenses/Fox-LICENSE.txt) and [licenses/CC-BY-4.0.txt](licenses/CC-BY-4.0.txt).

## Khronos glTF Sample Assets — CesiumMan

- Local file: `raw/CesiumMan.glb` (unmodified upstream binary from [KhronosGroup/glTF-Sample-Assets](https://github.com/KhronosGroup/glTF-Sample-Assets), `Models/CesiumMan/glTF-Binary/CesiumMan.glb`).
- Creator: Cesium, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).
- The Cesium logo on the texture is a trademark owned by Cesium and used by permission under the Cesium Legal Mark Usage Guidelines; see [licenses/CesiumMan-LICENSE.txt](licenses/CesiumMan-LICENSE.txt) and [licenses/CC-BY-4.0.txt](licenses/CC-BY-4.0.txt).

## KayKit Adventurers 1.0 — Knight (derived)

- Local file: `raw/KayKit_Knight_Mixing.glb` (derived from `Knight.glb` in [KayKit Character Pack: Adventurers 1.0](https://github.com/KayKit-Game-Assets/KayKit-Character-Pack-Adventures-1.0) by Kay Lousberg).
- License: CC0 1.0 Universal; see [licenses/KayKit-LICENSE.txt](licenses/KayKit-LICENSE.txt).
- Upstream SHA-256: `60428e3abc09ba83e595d256e3af8c5c976b46cdae599f0802fc82b4a3445168`.
- Derived SHA-256: `159bba3a2d959c6877d26876db4e99e2fb72e781683f8895d6fa26f9088568cf` (`raw/prepare_kaykit_mixing.mjs`: detaches `root` from the identity `Rig` wrapper, adds reversed-remap `skin 1` for helmet/cape in a non-identity bind space, strips non-root translations and scale channels).

## UI font and sprites

- Font: Roboto Regular (`examples/ui_showcase/raw/font.ttf`), Google, [Apache License 2.0](https://github.com/googlefonts/roboto/blob/main/LICENSE).
- Slider and checkbox sprites: reused from `examples/ui_showcase/raw/`.
- Engine and showcase source code: [Neotolis Engine MIT license](licenses/Neotolis-MIT.txt).
