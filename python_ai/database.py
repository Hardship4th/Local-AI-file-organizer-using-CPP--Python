import sqlite3
from pathlib import Path
from typing import Any, Dict, List, Tuple

PROJECT_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_DB_PATH = PROJECT_ROOT / "data" / "organizer.db"


class IndexDatabase:
    """SQLite metadata & hash cache to avoid re-processing unchanged files."""

    def __init__(self, db_path: Path = DEFAULT_DB_PATH) -> None:
        self.db_path = Path(db_path)
        self.db_path.parent.mkdir(parents=True, exist_ok=True)
        self.conn = sqlite3.connect(str(self.db_path))
        self.conn.row_factory = sqlite3.Row
        self._init_schema()

    def _init_schema(self) -> None:
        with self.conn:
            self.conn.execute(
                """
                CREATE TABLE IF NOT EXISTS files (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    path TEXT UNIQUE NOT NULL,
                    ext TEXT NOT NULL,
                    size INTEGER NOT NULL,
                    hash TEXT NOT NULL,
                    is_duplicate INTEGER NOT NULL DEFAULT 0,
                    indexed_text INTEGER NOT NULL DEFAULT 0,
                    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
                )
                """
            )
            self.conn.execute(
                "CREATE INDEX IF NOT EXISTS idx_files_hash ON files(hash)"
            )

    def sync_scan_results(self, scan_data: Dict[str, Any]) -> Tuple[List[Dict[str, Any]], int]:
        """
        Upsert scan results from C++ engine into SQLite.
        Returns (files_to_index, skipped_count) where files_to_index are new
        or modified files whose content hash hasn't been indexed yet.
        """
        files_to_index: List[Dict[str, Any]] = []
        skipped_count = 0

        existing_rows = self.conn.execute(
            "SELECT path, hash, indexed_text FROM files"
        ).fetchall()
        existing_map = {
            row["path"]: (row["hash"], bool(row["indexed_text"]))
            for row in existing_rows
        }

        upsert_rows = []
        for f in scan_data.get("files", []):
            path = f["path"]
            ext = f["ext"]
            size = int(f["size"])
            file_hash = f["hash"]
            is_dup = 1 if f.get("duplicate") else 0

            prev = existing_map.get(path)
            if prev is not None and prev[0] == file_hash and prev[1]:
                # Same path, same content hash, already indexed -> skip OCR/embedding
                skipped_count += 1
                kept_indexed = 1
            else:
                if file_hash:
                    files_to_index.append(f)
                kept_indexed = 0

            upsert_rows.append((path, ext, size, file_hash, is_dup, kept_indexed))

        with self.conn:
            self.conn.executemany(
                """
                INSERT INTO files (path, ext, size, hash, is_duplicate, indexed_text)
                VALUES (?, ?, ?, ?, ?, ?)
                ON CONFLICT(path) DO UPDATE SET
                    ext = excluded.ext,
                    size = excluded.size,
                    hash = excluded.hash,
                    is_duplicate = excluded.is_duplicate,
                    indexed_text = excluded.indexed_text,
                    updated_at = CURRENT_TIMESTAMP
                """,
                upsert_rows,
            )

        return files_to_index, skipped_count

    def mark_indexed(self, path: str) -> None:
        with self.conn:
            self.conn.execute(
                "UPDATE files SET indexed_text = 1 WHERE path = ?",
                (path,),
            )

    def get_duplicates(self) -> List[Dict[str, Any]]:
        rows = self.conn.execute(
            """
            SELECT path, ext, size, hash
            FROM files
            WHERE is_duplicate = 1
            ORDER BY hash, path
            """
        ).fetchall()
        return [dict(r) for r in rows]

    def close(self) -> None:
        self.conn.close()