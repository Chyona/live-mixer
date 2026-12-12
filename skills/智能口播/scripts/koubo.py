#!/usr/bin/env python3
"""智能口播 CLI 入口。

用法：
    python3 scripts/koubo.py                       # 查看准备提示
    python3 scripts/koubo.py doctor --ping         # 检查环境与密钥
    python3 scripts/koubo.py run --video 口播.mp4  # 纯口播成片
    python3 scripts/koubo.py run --video 口播.mp4 --materials 素材1.jpg 素材2.mp4
    python3 scripts/koubo.py download-draft --draft-url '...'

所有命令把进度写到 stderr，把结果 JSON 写到 stdout。
"""

from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from cli import main  # noqa: E402

if __name__ == "__main__":
    raise SystemExit(main())
