"""智能混剪助手命令行入口。

对应 LiveMix 客户端的「智能混剪」：
用户先输入标题或文案 → 生成/整理文案 → 选择配音 → 确认后混剪成片。
"""

from __future__ import annotations

import cli

if __name__ == "__main__":
    raise SystemExit(cli.main())
