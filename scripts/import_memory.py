"""Merge an AstrBot memory.db into a stopped SesameBot instance's data/memory."""

import argparse
from collections import Counter
from contextlib import closing
import json
import os
from pathlib import Path
import sqlite3
import tempfile


def read_jsonl(path):
    if path.exists():
        with path.open(encoding="utf-8") as source:
            for line in source:
                if line.strip():
                    yield json.loads(line)


def legacy_row(row):
    if "type" not in row and row.get("tags"):
        row["type"] = row["tags"][0]
    if row.get("type") == "person" and not row.get("qq"):
        name_and_qq, separator, profile = row.get("text", "").partition(")：")
        name, opening, qq = name_and_qq.rpartition("(")
        if separator and opening and qq.isdecimal():
            row.update(qq=qq, name=name, profile=profile)
    return row


def key(row):
    kind = row["type"]
    if kind == "relation":
        a, b = row["a"], row["b"]
        if row["kind"] != "admin":
            a, b = sorted((a, b))
        return kind, a, b, row["kind"]
    if kind == "pending":
        message = row.get("message")
        if message:
            return kind, row["group"], message
        return kind, row["group"], row["qq"], row["time"], row["text"]
    field = {"event": "text", "person": "qq", "video": "link"}.get(kind)
    return (kind, row.get(field, "").strip()) if field else None


def old_rows(db):
    yield from db.execute("""SELECT 'event' AS type, summary AS text, importance,
        time AS created_at FROM events WHERE trim(summary) <> '' ORDER BY id""")
    yield from db.execute("SELECT 'person' AS type, qq, name, profile FROM persons ORDER BY qq")
    yield from db.execute("SELECT 'relation' AS type, a, b, kind, weight FROM person_edges")
    video_columns = {row["name"] for row in db.execute("PRAGMA table_info(videos)")}
    importance = "importance" if "importance" in video_columns else "1.0 AS importance"
    yield from db.execute(f"""SELECT 'video' AS type, link, title, summary,
        watched_at, {importance} FROM videos ORDER BY id""")
    pending_columns = {row["name"] for row in db.execute("PRAGMA table_info(pending)")}
    is_bot = "is_bot AS bot" if "is_bot" in pending_columns else "0 AS bot"
    yield from db.execute(f"""SELECT 'pending' AS type, message_id AS message,
        group_id AS 'group', time, qq, text, {is_bot} FROM pending ORDER BY rowid""")


DATABASE_TABLES = {
    "event": ("events", {"id": "id", "text": "summary", "importance": "importance", "created_at": "time"}),
    "person": ("persons", {"qq": "qq", "name": "name", "profile": "profile"}),
    "relation": ("person_edges",
                 {"a": "a", "b": "b", "kind": "kind", "weight": "weight"}),
    "video": ("videos", {field: field for field in
               ("id", "link", "title", "summary", "watched_at", "importance")}),
    "pending": ("pending", {"id": "rowid", "message": "message_id", "group": "group_id",
                                     "time": "time", "qq": "qq", "text": "text", "bot": "is_bot"}),
}


def merge_rows(db, existing, next_id, insert):
    added = Counter()
    for old in old_rows(db):
        row = {name: value for name, value in dict(old).items() if value is not None}
        kind = row["type"]
        for field in ("qq", "a", "b", "group", "message"):
            if field in row:
                row[field] = str(row[field])
        if kind == "pending":
            row["bot"] = bool(row["bot"])
            row.setdefault("text", "")
            row.setdefault("qq", "")
            row.setdefault("time", 0)
        identity = key(row)
        if identity in existing:
            continue
        if kind in ("event", "video", "pending"):
            row["id"] = next_id
            next_id += 1
        insert(row)
        added[kind] += 1
        existing.add(identity)
    return next_id, dict.fromkeys(DATABASE_TABLES, 0) | dict(added)


def import_database(source, file, dry_run):
    mode = "ro" if dry_run else "rw"
    with closing(sqlite3.connect(file.resolve().as_uri() + "?mode=" + mode, uri=True)) as target:
        target.row_factory = sqlite3.Row
        with target:
            target.execute("BEGIN" if dry_run else "BEGIN IMMEDIATE")
            version = target.execute("SELECT value FROM memory_meta WHERE key='next_id'").fetchone()
            if version is None:
                raise ValueError("SesameBot memory.db has not completed migration")

            existing = set()
            for kind, (table, fields) in DATABASE_TABLES.items():
                columns = ", ".join(f'{column} AS "{name}"' for name, column in fields.items())
                for row in target.execute(f"SELECT {columns} FROM {table}"):
                    record = {name: value for name, value in dict(row).items() if value is not None}
                    existing.add(key(dict(record, type=kind)))

            def insert(row):
                if dry_run:
                    return
                table, fields = DATABASE_TABLES[row["type"]]
                columns = ", ".join(fields.values())
                placeholders = ", ".join("?" for _ in fields)
                target.execute(f"INSERT INTO {table}({columns}) VALUES ({placeholders})",
                               tuple(row.get(field) for field in fields))

            next_id, counts = merge_rows(source, existing, version["value"], insert)
            if not dry_run:
                target.execute("UPDATE memory_meta SET value=? WHERE key='next_id'", (next_id,))
            return counts


def import_memory(source, target, dry_run):
    file = target / "memory.db"
    with closing(sqlite3.connect(source.resolve().as_uri() + "?mode=ro", uri=True)) as db:
        db.row_factory = sqlite3.Row
        db.execute("BEGIN")
        if file.exists():
            return import_database(db, file, dry_run)
        return import_legacy_snapshot(db, target, dry_run)


def import_legacy_snapshot(source, target, dry_run):
    snapshot = target / "memory-v2.json"
    rows = json.loads(snapshot.read_text(encoding="utf-8")) if snapshot.exists() else [
        legacy_row(row) for row in read_jsonl(target / "memory.jsonl")
    ]
    if not isinstance(rows, list):
        raise ValueError("memory-v2.json must contain an array")
    watermark = max((row["id"] for row in rows if row.get("type") == "watermark"), default=0)
    rows = [row for row in rows if row.get("type") != "watermark"]
    rows.extend(row for row in read_jsonl(target / "pending.jsonl")
                if row.get("type") == "pending" and row["id"] > watermark)
    next_id = max([watermark] + [row["id"] for row in rows if isinstance(row.get("id"), int)]) + 1
    for row in rows:
        if row.get("type") in ("event", "video", "pending") and (
            not isinstance(row.get("id"), int) or row["id"] <= 0
        ):
            row["id"] = next_id
            next_id += 1
    existing = {key(row) for row in rows if "type" in row}
    next_id, added = merge_rows(source, existing, next_id, rows.append)

    if not dry_run and any(added.values()):
        target.mkdir(parents=True, exist_ok=True)
        rows.append({"type": "watermark", "id": next_id - 1})
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=target, delete=False) as output:
            temporary = Path(output.name)
            try:
                json.dump(rows, output, ensure_ascii=False, separators=(",", ":"))
                output.flush()
                os.fsync(output.fileno())
                output.close()
                os.replace(temporary, snapshot)
            finally:
                output.close()
                temporary.unlink(missing_ok=True)
    return added


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="AstrBot memory.db")
    parser.add_argument("target", type=Path, help="SesameBot data/memory directory")
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()
    print(json.dumps(import_memory(args.source, args.target, args.dry_run)))
