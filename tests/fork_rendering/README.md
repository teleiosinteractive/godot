# Fork rendering tests

This fork adds two things to Godot: FSR 3/4 upscaling, and a way for games to light the scene with ray
tracing of their own. These tests draw small scenes with both and check the pictures, so that a merge from
upstream that breaks either is noticed even if it still compiles. They need no other project and none of
upstream's files.

After merging upstream, build the editor and run:

```
python tests/fork_rendering/run.py
```

It takes about ten seconds and exits with 0 if all is well. `python tests/fork_rendering/run.py fsr -v` runs one test
and prints everything it measured; `--godot <path>` tests another executable. The pictures of the FSR test
are saved in `shots/`.

| Test | Checks |
| --- | --- |
| `api` | The methods, constants and enum values games and their saved settings use, without a graphics card. |
| `fsr` | For each version AMD's DLL has: a still picture settles; still and moving, it's closer to the real thing (drawn at twice the size) than plain scaling; a cut leaves nothing behind; a moving pane of glass leaves no trail; sizes and scales can change. |
| `fsr_without_dlls` | Without AMD's DLLs, FSR 2 is used, and the reason is given. |
| `ray_traced_lighting` | `RenderSceneBuffersRD.set_ray_traced_lighting()`: each channel dims its own kind of light only; reflections replace the sky's, and indirect light the ambient light and SSIL; see-through things are lit as usual; it lasts one frame. Without anti-aliasing and with MSAA, TAA and FSR 2. The lighting is made up, so it needs no ray tracing hardware. |
| `ray_query` | The parts of Godot that a game's ray tracing is built on: acceleration structures rebuilt every frame, ray queries in compute shaders, `sky_bake_panorama()`. |

Checking everything takes Windows, a graphics card that can trace rays, and `amd_fidelityfx_loader_vk.dll`
and `amd_fidelityfx_upscaler_vk.dll` next to the executable in `bin/`. What can't be checked counts as failed,
because a merge that breaks how support is found looks just the same; `--allow-skips` lets it pass.

The limits in `fsr_test.gd` were set on a Radeon RX 9070 XT with FSR 4.1.2, 3.1.6 and 2.3.4, between what each
measures when it works and what it measures without the jitter, motion or reset it's given. Another version
of the DLL may need others: look at the pictures first.

Not checked: games' own ray tracing shaders, exported games, multiview (XR), frame rates.
