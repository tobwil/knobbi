#!/usr/bin/env python3
"""Claude Code hook for cloud sessions: publishes the event to ntfy, where knobd picks it up.

Part of the knobbi-cloud plugin (add it once at claude.ai and it runs in every cloud session), or
copy it into a repository as .claude/hooks/knobbi-cloud-hook.py with knobd/cloud-hooks.json. It only sends when it runs in a cloud session
(CLAUDE_CODE_REMOTE=true) and KNOBBI_NTFY_TOPIC is set in the cloud environment, so local
sessions in the same repository are not reported twice. It never blocks Claude: any error
is ignored and it always exits 0 without output.

Environment:
  KNOBBI_NTFY_TOPIC   topic name (required); use a long random name
  KNOBBI_NTFY_SERVER  default https://ntfy.sh
  KNOBBI_NTFY_TOKEN   optional access token for a protected topic
"""

import json
import os
import sys
import urllib.request

EVENTS = {"SessionStart", "UserPromptSubmit", "PermissionRequest", "Notification", "Stop", "StopFailure", "SessionEnd"}


def clip(text, limit):
    text = " ".join(str(text or "").split())
    return text if len(text) <= limit else text[: limit - 1] + "…"


def main():
    topic = os.environ.get("KNOBBI_NTFY_TOPIC", "")
    if not topic or os.environ.get("CLAUDE_CODE_REMOTE") != "true":
        return
    payload = json.load(sys.stdin)
    event = payload.get("hook_event_name")
    if event not in EVENTS:
        return
    name = payload.get("session_title") or os.path.basename(payload.get("cwd") or "") or "Claude"
    data = {"knobbi": 1, "event": event, "session": payload.get("session_id", ""), "name": clip(name, 40)}
    if event == "Stop":
        data["text"] = clip(payload.get("last_assistant_message"), 300)
    elif event == "Notification":
        data["message"] = clip(payload.get("message"), 200)
        data["ntype"] = payload.get("notification_type", "")
    elif event == "PermissionRequest":
        tool_input = payload.get("tool_input") or {}
        data["tool"] = payload.get("tool_name", "")
        data["detail"] = clip(tool_input.get("command") or tool_input.get("file_path") or "", 200)
    elif event == "UserPromptSubmit":
        data["text"] = ""  # prompts stay private
    body = {"topic": topic, "title": f"Claude · {data['name']}", "message": json.dumps(data, ensure_ascii=False),
            "tags": ["knobbi", event]}
    server = os.environ.get("KNOBBI_NTFY_SERVER", "https://ntfy.sh").rstrip("/")
    req = urllib.request.Request(server + "/", data=json.dumps(body).encode(), method="POST",
                                 headers={"Content-Type": "application/json", "User-Agent": "knobbi-cloud-hook"})
    if token := os.environ.get("KNOBBI_NTFY_TOKEN"):
        req.add_header("Authorization", f"Bearer {token}")
    urllib.request.urlopen(req, timeout=5).close()


if __name__ == "__main__":
    try:
        main()
    except Exception:
        pass
    sys.exit(0)
