"""Regenerate protobuf/gRPC stubs from ../proto into the pb package.

The stock ``grpc_tools.protoc`` output cross-imports sibling modules with an
absolute ``from onyx.v1 import ...`` that only resolves if the generated tree
sits at the top of ``sys.path``. We rewrite those to the fully-qualified
package path so the stubs import cleanly no matter the working directory.
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

_ROOT = Path(__file__).resolve().parent.parent
_PROTO_DIR = _ROOT.parent / "proto"
_PB_DIR = _ROOT / "src" / "onyx_sidecar" / "pb"
_PB_PACKAGE = "onyx_sidecar.pb"
_PROTO_FILES = ["onyx/v1/onyx.proto", "onyx/v1/agent.proto"]

_ABSOLUTE_IMPORT = re.compile(r"^from onyx\.v1 import ", re.MULTILINE)


def _generate() -> None:
    cmd = [
        sys.executable,
        "-m",
        "grpc_tools.protoc",
        f"-I{_PROTO_DIR}",
        f"--python_out={_PB_DIR}",
        f"--grpc_python_out={_PB_DIR}",
        f"--pyi_out={_PB_DIR}",
        *_PROTO_FILES,
    ]
    subprocess.run(cmd, check=True)


def _write_init_files() -> None:
    for pkg_dir in (_PB_DIR, _PB_DIR / "onyx", _PB_DIR / "onyx" / "v1"):
        pkg_dir.mkdir(parents=True, exist_ok=True)
        (pkg_dir / "__init__.py").write_text("")


def _rewrite_imports() -> None:
    replacement = f"from {_PB_PACKAGE}.onyx.v1 import "
    for path in (_PB_DIR / "onyx" / "v1").glob("*.py*"):
        text = path.read_text()
        rewritten = _ABSOLUTE_IMPORT.sub(replacement, text)
        if rewritten != text:
            path.write_text(rewritten)


def main() -> None:
    _PB_DIR.mkdir(parents=True, exist_ok=True)
    _generate()
    _write_init_files()
    _rewrite_imports()
    print(f"Generated protobuf stubs into {_PB_DIR}")


if __name__ == "__main__":
    main()
