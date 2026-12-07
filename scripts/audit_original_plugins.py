# 全量扫描原版 AstrBot 插件的所有接入点。
# 覆盖：llm_tool 工具、command 命令、事件钩子、过滤器、后台任务、配置项。
import io
import json
import os
import re

PLUGINS_DIR = r"D:\qbot\_backup\pre4294\plugins"
OUTPUT = os.path.join(os.environ.get("TEMP", "."), "plugin_audit.json")

# 装饰器 -> 接入点类型
DECORATOR_PATTERN = re.compile(
    r"@(?:filter\.)?([a-z_]+)\(\s*(?:name\s*=\s*\"([^\"]+)\")?([^)]*)\)"
)
DEF_PATTERN = re.compile(r"^\s*(?:async\s+)?def\s+([a-zA-Z_][a-zA-Z0-9_]*)\s*\(")
DOC_PATTERN = re.compile(r"^\s*\"\"\"(.*)$")

report = {}

for plugin_name in sorted(os.listdir(PLUGINS_DIR)):
    plugin_path = os.path.join(PLUGINS_DIR, plugin_name)
    if not os.path.isdir(plugin_path):
        continue

    entry = {
        "tools": [],
        "commands": [],
        "hooks": [],
        "filters": [],
        "background": [],
        "files": [],
        "total_lines": 0,
    }

    for root, _dirs, files in os.walk(plugin_path):
        for filename in files:
            if not filename.endswith(".py"):
                continue
            file_path = os.path.join(root, filename)
            relative = os.path.relpath(file_path, plugin_path)

            try:
                lines = io.open(file_path, encoding="utf-8", errors="ignore").read().splitlines()
            except Exception:
                continue

            entry["files"].append(relative)
            entry["total_lines"] += len(lines)

            pending = []  # 当前函数上方累积的装饰器

            for index, line in enumerate(lines):
                stripped = line.strip()

                match = DECORATOR_PATTERN.search(stripped)
                if match and stripped.startswith("@"):
                    kind = match.group(1)
                    name = match.group(2)
                    pending.append((kind, name, relative))
                    continue

                define = DEF_PATTERN.match(line)
                if define and pending:
                    func = define.group(1)
                    # 取函数体首行 docstring 作为用途
                    doc = ""
                    for look in range(index + 1, min(index + 8, len(lines))):
                        text = lines[look].strip()
                        if not text:
                            continue
                        doc_match = DOC_PATTERN.match(text)
                        if doc_match:
                            doc = doc_match.group(1).strip()
                        break

                    for kind, name, source in pending:
                        label = name or func
                        record = {
                            "name": label,
                            "function": func,
                            "doc": doc[:80],
                            "file": source,
                        }
                        if kind == "llm_tool":
                            entry["tools"].append(record)
                        elif kind in ("command", "command_group"):
                            entry["commands"].append(record)
                        elif kind in (
                            "on_llm_request",
                            "on_llm_response",
                            "on_decorating_result",
                            "on_astrbot_loaded",
                            "on_platform_loaded",
                        ):
                            entry["hooks"].append(record)
                        elif kind in (
                            "event_message_type",
                            "platform_adapter_type",
                            "permission_type",
                            "regex",
                        ):
                            entry["filters"].append(record)
                        else:
                            entry["hooks"].append(dict(record, kind=kind))

                    pending = []
                    continue

                if stripped and not stripped.startswith("#") and not stripped.startswith("@"):
                    pending = []

            # 后台任务：create_task / asyncio.sleep 循环
            for index, line in enumerate(lines):
                if "asyncio.create_task" in line or "ensure_future" in line:
                    entry["background"].append(
                        {"file": relative, "line": index + 1, "code": line.strip()[:70]}
                    )

    report[plugin_name] = entry

with io.open(OUTPUT, "w", encoding="utf-8") as handle:
    json.dump(report, handle, ensure_ascii=False, indent=2)

# 控制台摘要
total_tools = 0
for name, data in report.items():
    short = name.replace("astrbot_plugin_", "")
    total_tools += len(data["tools"])
    print(
        "%-28s 工具%d 命令%d 钩子%d 过滤%d 后台%d  %d行"
        % (
            short,
            len(data["tools"]),
            len(data["commands"]),
            len(data["hooks"]),
            len(data["filters"]),
            len(data["background"]),
            data["total_lines"],
        )
    )
print()
print("合计工具数:", total_tools)
print("报告:", OUTPUT)
