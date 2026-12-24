# Actions used by the Solar3D Fusion build

Copies of the official actions the Windows build uses, kept in this repository so the build runs even when the
repository's Actions setting only allows its own actions (Settings > Actions > General).

| Folder | Copied from | Commit |
|---|---|---|
| cache | actions/cache v5 | caa296126883cff596d87d8935842f9db880ef25 |
| upload-artifact | actions/upload-artifact v7 | cf430e030ddbb5b0abf93d22962f4752f3646cd9 |
| setup-msbuild | microsoft/setup-msbuild v2 | 6fb02220983dee41ce7ae257b6f4d8f9bf5ed4ce |

Each folder keeps its original LICENSE (MIT). Only action.yml and the built dist/ files are copied.
