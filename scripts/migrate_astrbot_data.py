# 把 AstrBot 时代的插件数据迁移到 SesameBot 的数据目录。
# 迁移内容：
#   1. 表情包图片 + 人工标注索引（caption / tags）
#   2. 长期记忆（events 事件 + persons 人物档案），并调用 Ollama 补算向量
# 用法：python migrate_astrbot_data.py
import io
import json
import os
import shutil
import sqlite3
import urllib.request

ASTRBOT = r"D:\qbot\.astrbot\data\plugin_data"
TARGET = r"D:\sesamebot\sesamebot\build\bin"
OLLAMA = "http://127.0.0.1:11434/api/embeddings"
MODEL = "bge-m3"

report = []


def embed(text):
    """调用 Ollama 取向量，失败返回 None"""
    try:
        payload = json.dumps({"model": MODEL, "prompt": text}).encode("utf-8")
        request = urllib.request.Request(
            OLLAMA, data=payload, headers={"Content-Type": "application/json"}
        )
        with urllib.request.urlopen(request, timeout=60) as response:
            data = json.load(response)
            values = data.get("embedding")
            return values if isinstance(values, list) and values else None
    except Exception as error:
        report.append("    embed failed: %s" % error)
        return None


# ---------- 1. 表情包 ----------

def migrate_memes():
    source = os.path.join(ASTRBOT, "astrbot_plugin_sesame_meme")
    index_path = os.path.join(source, "meme_index.json")
    if not os.path.exists(index_path):
        report.append("MEME: 索引不存在，跳过")
        return

    data = json.load(io.open(index_path, encoding="utf-8"))
    entries = data.get("entries") or {}

    image_dir = os.path.join(TARGET, "memes", "images")
    os.makedirs(image_dir, exist_ok=True)

    migrated = []
    copied = 0
    for key, entry in entries.items():
        relative = entry.get("file", "")
        if not relative:
            continue
        source_file = os.path.join(source, "memes", relative.replace("/", os.sep))
        if not os.path.exists(source_file):
            report.append("  MEME 缺文件: %s" % relative)
            continue

        name = os.path.basename(source_file)
        target_file = os.path.join(image_dir, name)
        if not os.path.exists(target_file):
            shutil.copy2(source_file, target_file)
            copied += 1

        migrated.append(
            {
                "id": key,
                "file": "images/" + name,
                "category": entry.get("category", "全部"),
                "caption": entry.get("caption", ""),
                "tags": entry.get("tags") or [],
                "text": entry.get("text", ""),
            }
        )

    out_index = os.path.join(TARGET, "memes", "index.json")
    with io.open(out_index, "w", encoding="utf-8", newline="\n") as handle:
        json.dump(migrated, handle, ensure_ascii=False, indent=2)

    report.append(
        "MEME: 条目 %d 条，新复制图片 %d 张 -> %s" % (len(migrated), copied, out_index)
    )


# ---------- 2. 长期记忆 ----------

def migrate_memory():
    db_path = os.path.join(ASTRBOT, "astrbot_plugin_sesame_memory", "memory.db")
    if not os.path.exists(db_path):
        report.append("MEMORY: 数据库不存在，跳过")
        return

    target_dir = os.path.join(TARGET, "data", "memory")
    os.makedirs(target_dir, exist_ok=True)
    out_path = os.path.join(target_dir, "memory.jsonl")

    # 保留已有条目，避免重复写入
    existing = set()
    if os.path.exists(out_path):
        for line in io.open(out_path, encoding="utf-8"):
            try:
                existing.add(json.loads(line).get("text", ""))
            except Exception:
                pass

    connection = sqlite3.connect(db_path)
    cursor = connection.cursor()

    records = []

    # 事件记忆
    for row in cursor.execute("SELECT id, summary, importance, time FROM events"):
        summary = (row[1] or "").strip()
        if not summary:
            continue
        importance = float(row[2] or 0.0)
        # 低重要性的流水事件不迁，避免污染检索
        if importance < 0.3:
            continue
        records.append(
            {
                "text": summary,
                "tags": ["event"],
                "importance": importance,
                "created_at": int(row[3] or 0),
            }
        )

    # 人物档案
    for row in cursor.execute("SELECT qq, name, profile FROM persons"):
        name = (row[1] or "").strip()
        profile = (row[2] or "").strip()
        if not profile:
            continue
        records.append(
            {
                "text": "%s(%s)：%s" % (name or row[0], row[0], profile),
                "tags": ["person"],
                "importance": 0.8,
                "created_at": 0,
            }
        )

    connection.close()

    written = 0
    skipped = 0
    with io.open(out_path, "a", encoding="utf-8", newline="\n") as handle:
        for index, record in enumerate(records):
            if record["text"] in existing:
                skipped += 1
                continue

            vector = embed(record["text"])
            item = {
                "id": "migrated-%04d" % index,
                "text": record["text"],
                "tags": record["tags"],
                "created_at": record["created_at"],
                "embedding": vector or [],
            }
            handle.write(json.dumps(item, ensure_ascii=False) + "\n")
            written += 1
            if written % 20 == 0:
                print("  已写入 %d 条…" % written, flush=True)

    report.append(
        "MEMORY: 候选 %d 条，写入 %d 条，跳过重复 %d 条 -> %s"
        % (len(records), written, skipped, out_path)
    )


if __name__ == "__main__":
    print("开始迁移…")
    migrate_memes()
    print("表情包完成")
    migrate_memory()
    print("记忆完成")
    print()
    print("=== 迁移报告 ===")
    for line in report:
        print(line)
