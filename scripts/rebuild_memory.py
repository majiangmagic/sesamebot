# 重建记忆库：把 AstrBot 的事件、人物、关系、视频统一成一种 JSONL 格式。
# 每行一个对象，type 区分 event / person / relation / video，向量按需补算。
import io
import json
import os
import sqlite3
import urllib.request

ASTRBOT_DB = r"D:\qbot\.astrbot\data\plugin_data\astrbot_plugin_sesame_memory\memory.db"
TARGET_FILE = r"D:\sesamebot\sesamebot\build\bin\data\memory\memory.jsonl"
OLLAMA = "http://127.0.0.1:11434/api/embeddings"
MODEL = "bge-m3"


def embed(text):
    """调用 Ollama 取向量，失败返回空数组"""
    try:
        payload = json.dumps({"model": MODEL, "prompt": text}).encode("utf-8")
        request = urllib.request.Request(
            OLLAMA, data=payload, headers={"Content-Type": "application/json"}
        )
        with urllib.request.urlopen(request, timeout=60) as response:
            data = json.load(response)
            values = data.get("embedding")
            return values if isinstance(values, list) and values else []
    except Exception:
        return []


def main():
    if not os.path.exists(ASTRBOT_DB):
        print("找不到 AstrBot 记忆库:", ASTRBOT_DB)
        return

    connection = sqlite3.connect(ASTRBOT_DB)
    cursor = connection.cursor()

    records = []

    # 事件记忆
    for row in cursor.execute("SELECT id, summary, importance, time FROM events"):
        summary = (row[1] or "").strip()
        if not summary:
            continue
        importance = float(row[2] or 0.0)
        if importance < 0.3:
            continue
        records.append(
            {
                "type": "event",
                "id": "ev-%s" % row[0],
                "text": summary,
                "importance": round(importance, 3),
                "created_at": int(row[3] or 0),
                "embedding": [],
            }
        )

    # 人物档案
    persons = {}
    for row in cursor.execute("SELECT qq, name, profile FROM persons"):
        qq = str(row[0] or "").strip()
        name = (row[1] or "").strip()
        profile = (row[2] or "").strip()
        if not qq or not profile:
            continue
        persons[qq] = name
        records.append(
            {
                "type": "person",
                "qq": qq,
                "name": name,
                "profile": profile,
                "embedding": [],
            }
        )

    # 人物关系
    for row in cursor.execute("SELECT a, b, kind, weight FROM person_edges"):
        a = str(row[0] or "").strip()
        b = str(row[1] or "").strip()
        if not a or not b:
            continue
        records.append(
            {
                "type": "relation",
                "a": a,
                "b": b,
                "a_name": persons.get(a, ""),
                "b_name": persons.get(b, ""),
                "kind": (row[2] or "unknown").strip(),
                "weight": float(row[3] or 0.0),
            }
        )

    # 看过的视频
    for row in cursor.execute(
        "SELECT id, link, title, summary, watched_at, importance FROM videos"
    ):
        link = (row[1] or "").strip()
        title = (row[2] or "").strip()
        summary = (row[3] or "").strip()
        if not link and not title:
            continue
        records.append(
            {
                "type": "video",
                "id": "vd-%s" % row[0],
                "link": link,
                "title": title,
                "summary": summary,
                "watched_at": int(row[4] or 0),
                "importance": float(row[5] or 0.0),
                "embedding": [],
            }
        )

    connection.close()

    # 只有需要语义检索的类型才补向量
    need_vector = ("event", "person", "video")
    written = 0
    os.makedirs(os.path.dirname(TARGET_FILE), exist_ok=True)

    with io.open(TARGET_FILE, "w", encoding="utf-8", newline="\n") as handle:
        for record in records:
            if record["type"] in need_vector:
                if record["type"] == "person":
                    text = "%s(%s)：%s" % (
                        record["name"] or record["qq"],
                        record["qq"],
                        record["profile"],
                    )
                elif record["type"] == "video":
                    text = "%s %s" % (record["title"], record["summary"])
                else:
                    text = record["text"]
                record["embedding"] = embed(text)
            handle.write(json.dumps(record, ensure_ascii=False) + "\n")
            written += 1
            if written % 25 == 0:
                print("  已写入 %d 条…" % written, flush=True)

    counts = {}
    for record in records:
        counts[record["type"]] = counts.get(record["type"], 0) + 1
    print()
    print("=== 重建完成 ===")
    for kind, count in sorted(counts.items()):
        print("  %s: %d 条" % (kind, count))
    print("  合计: %d 条 -> %s" % (written, TARGET_FILE))
    print("  文件大小: %.1f KB" % (os.path.getsize(TARGET_FILE) / 1024.0))


if __name__ == "__main__":
    main()
