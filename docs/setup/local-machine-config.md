# Local Machine Configuration

RedClawDesktop keeps machine-specific paths outside tracked repository files.

## Configure a workstation

1. Copy `CMakeUserPresets.example.json` to `CMakeUserPresets.json`.
2. Set `VCPKG_ROOT` in the local file to the absolute path of your vcpkg checkout.
3. Keep `CMakeUserPresets.json` untracked; it is covered by `.gitignore`.
4. Configure and build with the local presets:

```powershell
cmake --preset vs2022-x64-local --fresh
.\build.ps1
```

Use `CMakeUserPresets.json`, the process environment, or IDE-local settings for other workstation-specific values. The two RedClaw development machines share the layout below. Other clones keep their own paths only in the untracked preset.

## P2P SDK and vcpkg

Use [RedClawP2P v0.3.1](https://github.com/70565912/RedClawP2P/releases/tag/v0.3.1) with native video support. The SDK source is the sibling repository `F:\RedClawP2P`. Desktop consumes the prefix installed from that source, not the source tree and not a snapshot under `RedClawDesktop\local`.

| Use | Path |
| --- | --- |
| SDK source | `F:\RedClawP2P` |
| SDK install prefix | `F:\RedClawP2P\out\install` |
| `RedClawP2P_DIR` | `F:/RedClawP2P/out/install/lib/cmake/RedClawP2P` |
| vcpkg | `E:\SDK\vcpkg` |

Set `REDCLAW_P2P_DOWNLOAD` to `OFF`. After the SDK source changes, install both configurations into the same prefix, then configure Desktop:

```powershell
$env:VCPKG_ROOT = 'E:\SDK\vcpkg'
cmake -S F:\RedClawP2P -B F:\RedClawP2P\build\vs2022-x64 -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE=E:/SDK/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build F:\RedClawP2P\build\vs2022-x64 --config Debug
cmake --install F:\RedClawP2P\build\vs2022-x64 --config Debug --prefix F:\RedClawP2P\out\install
cmake --build F:\RedClawP2P\build\vs2022-x64 --config Release
cmake --install F:\RedClawP2P\build\vs2022-x64 --config Release --prefix F:\RedClawP2P\out\install
```

`out\` and `build\` are ignored by the SDK repository. Debug runtime DLLs are installed to `bin\Debug`; Release runtime DLLs are installed to `bin`.

## Build serialization

Only one configure, build, or test operation should run in a worktree at a time. If CMake reports another active operation or MSVC reports locked PDB, ILK, or output files, stop the competing operation and rerun the standard build entry point.

See `docs/setup/cmake-tools-api-failure-troubleshooting.md` for recovery steps. VS Code tasks use `scripts/service/run-cmake-guarded.ps1` to apply the same rule.
