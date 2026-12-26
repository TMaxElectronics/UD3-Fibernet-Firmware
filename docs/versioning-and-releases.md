# Version information and releases

The Fibernet firmware reports what it is in the same way the UD3 firmware does.

## What a build reports

| Where | What |
|---|---|
| Discovery reply (UDP 50022) | `FwVersion`, `FwBuild`, `FwCommit`, `FwAhead`, `FwDirty`, `HwTarget`, `BuildTime`, after the older fields |
| Terminal command `version` | the same for a person, plus MAC address and serial number |
| Start screen | one line below the logo |

- `FwVersion` is the nearest release tag reachable from the commit (`v0.9.0` gives `0.9.0`; the old tag `0.8` counts
  too). Without git or tags it is `FIBERNET_FW_BASE_VERSION` from `include/version_base.h`.
- `FwBuild` is `release` only for a build made by `tools/release.ps1`. Every other build is `custom`, also every
  build from MPLAB X, and reads like `custom, based on 0.8 (+65, dd58f81, modified)`.
- `FwDirty` is 1 when tracked files or submodules differ from the commit. Untracked files and what
  MPLAB X writes by itself (`nbproject/private`, the generated makefiles) don't count.

The values are written by `tools/version/gen_version.ps1`, which MPLAB X runs as the project's pre-build step
(`gen_version.sh` does the same on other systems). It writes `version_gen/version_gen.h` and `version_time.h`
(not in git) and never fails the build. `include/version_info.h` turns them into the texts above.

## Making a release

Teslaterm looks for releases of `TMaxElectronics/UD3-Fibernet-Firmware` on GitHub and offers the file
`UD3-Fibernet.hex` of the newest one (not prereleases, not drafts).

1. Commit everything, including the submodules: a release is built from the submodule commits the repository
   records, not from changes lying in their folders.
2. Set `FIBERNET_FW_BASE_VERSION` in `include/version_base.h` to the new version (for example `"0.9.0"`) and
   commit that.
3. Tag that commit: `git tag -a v0.9.0 -m "Fibernet firmware 0.9.0"`. The tag has to be `v` and three numbers.
4. Run `powershell -NoProfile -ExecutionPolicy Bypass -File tools\release.ps1`. It builds the tag in a separate
   folder and writes `release\0.9.0\UD3-Fibernet.hex` and `manifest.json` (and `build.log`). It stops with a reason
   if the tree is modified, the tag and `version_base.h` disagree, or the image is not one the SD bootloader can
   read. It needs git, MPLAB X and the XC32 version the project is set to. It uploads nothing.
5. Push the branch and the tag: `git push origin <branch> v0.9.0`.
6. On GitHub, create a release for the tag `v0.9.0`, attach `UD3-Fibernet.hex` and `manifest.json`, and publish it
   as a normal release.

`UD3-Fibernet.hex` is the application without the SD bootloader, the file that goes onto the card as `boot.hex`
(by FTP from Teslaterm's firmware update window, or by hand).
