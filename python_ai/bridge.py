import json
import subprocess
from pathlib import Path
from typing import Any, Dict

# Resolve project root dynamically: python_ai/bridge.py -> project_root/
PROJECT_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_SCANNER_EXE = PROJECT_ROOT / "cpp_engine" / "build" / "file_scanner.exe"


def run_cpp_scanner(
    target_dir: str,
    scanner_exe: Path = DEFAULT_SCANNER_EXE,
    timeout_sec: int = 120,
) -> Dict[str, Any]:
    """Invoke the compiled C++17 file_scanner binary and return parsed JSON."""
    exe_path = Path(scanner_exe)
    if not exe_path.is_file():
        raise FileNotFoundError(
            f"C++ scanner executable not found at: {exe_path}\n"
            "Build cpp_engine first with: cmake --build cpp_engine/build"
        )

    dir_path = Path(target_dir).expanduser().resolve()
    if not dir_path.is_dir():
        raise NotADirectoryError(f"Target directory does not exist: {dir_path}")

    result = subprocess.run(
        [str(exe_path), str(dir_path)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout_sec,
        check=False,
    )

    if result.returncode != 0:
        err_msg = result.stderr.strip() or f"Exited with code {result.returncode}"
        raise RuntimeError(f"C++ scanner failed: {err_msg}")

    try:
        return json.loads(result.stdout)
    except json.JSONDecodeError as exc:
        preview = result.stdout[:300]
        raise ValueError(
            f"Failed to parse JSON from C++ scanner: {exc}\nStdout preview: {preview}"
        ) from exc