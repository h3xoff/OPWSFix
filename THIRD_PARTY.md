# Third-party components

OPWSFix's own source code (everything under `src/` and `tests/`) contains no third-party code and links no external
libraries: the pattern scanner, ini parser, logger and patching code are written for this project. It is licensed
under the MIT licence in [`LICENSE`](LICENSE).

The release package also ships one third-party binary:

| Component | Version | Shipped as | Licence | Source |
|---|---|---|---|---|
| Ultimate ASI Loader by ThirteenAG | v10.0.4, x64 | `winmm.dll` | MIT | <https://github.com/ThirteenAG/Ultimate-ASI-Loader> |

- `winmm.dll` is the unmodified x64 release file of Ultimate ASI Loader v10.0.4
  (<https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/tag/v10.0.4>), whose original name is `dinput8.dll`.
  Its SHA-256 is listed in `README_UAL.txt`, next to `winmm.dll` in the release package (`dist/README_UAL.txt` in the
  source repository).
- Its licence text ships next to it as `LICENSE_UAL.txt` (`dist/LICENSE_UAL.txt` in the source repository).
- The release package includes `winmm.dll`. The source repository does not store it: to build a package from source,
  download the file yourself and place it at `dist\winmm.dll`, where `package.cmd` checks its SHA-256 and copies it.

Not included:
- **OptiScaler** (GPL-3.0) is used only by the optional companion mod OPWSUpscale. It is a separate download and is
  neither included in nor used by OPWSFix.
- ONE PIECE WORLD SEEKER and its files belong to their rights holders. OPWSFix ships no game file and does not change
  the game's files on disk.
