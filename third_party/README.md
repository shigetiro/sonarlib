# Third-party code

Code in this folder, and in the dependencies the build downloads, keeps its own license and notices:

- xxHash (`xxhash/`): BSD 2-Clause.
- SMAA (`smaa/`): MIT.
- basis_universal's transcoder (`basisu/`): Apache 2.0.
- Figtree and JetBrains Mono (`fonts/`): SIL Open Font License 1.1.
- Lucide's icons (`fonts/lucide/`): ISC.
- SDL3: zlib. Built from source, it is patched with sonarlib's fixes and pipeline cache, and with `SONAR_SDL3_RAYS`
  its ray queries (`sdl3/patches/`), altered source marked as such in each file it adds or changes.
- RmlUi: MIT.
- FreeType: the FreeType License.
- glslang, SPIRV-Cross, SPIRV-Headers and SPIRV-Tools: the build only.

The FSR 1 shaders are adapted from AMD's FidelityFX SDK (MIT), and the ambient occlusion from Intel's XeGTAO (MIT),
with their notices kept in the sources. The XeGTAO occlusion is to be replaced: it does not fit the renderer well.
