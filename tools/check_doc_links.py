#!/usr/bin/env python3
"""检查 docs/*.md 与 README 的本地链接。

把失效链接分成两类：
  * expected  —— 指向 build/ 或 /tmp 的当时产物（按“只保留最新 VPK / 阶段私有”策略删除）
  * broken    —— 其他失效（应修）

用法：python3 tools/check_doc_links.py [--all]
"""
from __future__ import annotations
import re, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LINK = re.compile(r'\]\(<?([^)>\s]+)>?\)')
FENCE = re.compile(r'```.*?```', re.S)
INLINE = re.compile(r'`[^`]*`')

def classify(target: str) -> str:
    t = target.lstrip('./')
    if t.startswith(('build/', '../build/', '../../build/')):
        return 'expected'
    if '/tmp/' in t or t.startswith('tmp/'):
        return 'expected'
    return 'broken'

def main() -> int:
    files = sorted((ROOT / 'docs').rglob('*.md')) + sorted(ROOT.glob('*.md'))
    expected: dict[str, list[str]] = {}
    broken: dict[str, list[str]] = {}
    total = 0
    for p in files:
        if not p.exists():
            continue
        text = p.read_text(errors='replace')
        text = FENCE.sub(' ', text)
        text = INLINE.sub(' ', text)
        for m in LINK.finditer(text):
            target = m.group(1).split('#')[0]
            if not target or target.startswith(('http', 'mailto:', '#')):
                continue
            total += 1
            if (p.parent / target).exists():
                continue
            bucket = classify(target)
            table = expected if bucket == 'expected' else broken
            table.setdefault(str(p.relative_to(ROOT)), []).append(target)
    ne = sum(len(v) for v in expected.values())
    nb = sum(len(v) for v in broken.values())
    print(f'links={total}  expected-broken={ne} ({len(expected)} files)  broken={nb} ({len(broken)} files)')
    if nb:
        for path, items in sorted(broken.items()):
            print(f'  {path}')
            for t in items[:6]:
                print(f'    -> {t}')
    return 1 if nb else 0

if __name__ == '__main__':
    sys.exit(main())
