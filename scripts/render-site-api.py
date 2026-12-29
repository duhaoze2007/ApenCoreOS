#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Render docs/api/README.md and README.zh-CN.md into the ApenCoreOS website.

A deliberately small Markdown subset is supported (the subset used by the
API docs): headings, paragraphs, flat lists, fenced code, pipe tables,
inline code, bold and links.  Output:
  <site>/api/index.html      (English)
  <site>/api/zh/index.html   (Chinese)
"""
import argparse
import html
import os
import re
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
DEFAULT_SITE = REPO.parent / "site" / "apencoreos"

TEMPLATE = """<!doctype html>
<html lang="{html_lang}">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{title}</title>
<meta name="description" content="{description}">
<meta name="theme-color" content="#050912">
<link rel="canonical" href="{canonical}">
<link rel="icon" href="/favicon.svg" type="image/svg+xml">
<link rel="stylesheet" href="/assets/site.css?v=20261229-api">
<link rel="stylesheet" href="/assets/docs.css?v=20261229-api">
</head>
<body class="docs-page">
<div class="scanlines" aria-hidden="true"></div>
<header class="site-header docs-header">
  <a class="brand" href="/" aria-label="ApenCoreOS home">
    <svg class="brand-mark" viewBox="0 0 64 64" aria-hidden="true">
      <defs><linearGradient id="markGrad" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#67e8f9"/><stop offset="1" stop-color="#a78bfa"/></linearGradient></defs>
      <path d="M32 5 55 18.8v26.4L32 59 9 45.2V18.8Z" fill="#050b16" stroke="url(#markGrad)" stroke-width="2.2"/>
      <path d="M32 17 45 48h-6.6l-2.2-6.3h-8.4L25.6 48H19Zm-1.1 18.8h3.9L32 28Z" fill="#e7f7ff"/>
      <circle cx="32" cy="32" r="2.4" fill="#22d3ee"/>
    </svg>
    <span class="brand-word">APENCORE<span class="brand-os">OS</span></span>
  </a>
  <nav class="nav" aria-label="Primary">
    <a href="/#overview">{nav_overview}</a>
    <a href="/#desktop">{nav_desktop}</a>
    <a href="/#ark">{nav_ark}</a>
    <a href="/#verify">{nav_verify}</a>
    <a class="api-active" href="{api_href}">{nav_api}</a>
  </nav>
  <div class="header-actions">
    <a class="lang-btn" href="{lang_href}" lang="{lang_hreflang}">{lang_label}</a>
    <a class="btn btn-ghost header-gh" href="https://github.com/duhaoze2007/ApenCoreOS" target="_blank" rel="noopener">GitHub ↗</a>
  </div>
</header>
<main class="docs-main">
  <div class="wrap">
    <section class="docs-banner">
      <div class="eyebrow"><span class="pulse" aria-hidden="true"></span><span>{eyebrow}</span></div>
      <h1>{title}</h1>
      <p class="docs-sub">{subtitle}</p>
      <div class="docs-meta">
        <span>{version_label}</span><span class="sep">/</span>
        <a href="{source_url}" target="_blank" rel="noopener">{source_label} ↗</a><span class="sep">/</span>
        <a href="https://github.com/duhaoze2007/ApenCoreOS" target="_blank" rel="noopener">GitHub ↗</a><span class="sep">/</span>
        <a href="/">{back_label}</a>
      </div>
    </section>
    <div class="docs-layout">
      <aside class="docs-aside" aria-label="{toc_label}">
        <nav class="docs-toc">
          <div class="toc-title">{toc_label}</div>
          {toc}
        </nav>
      </aside>
      <article class="docs-content">
{content}
      </article>
    </div>
  </div>
</main>
<footer class="site-footer">
  <div class="wrap footer-inner">
    <div class="footer-brand"><span class="brand-word">APENCORE<span class="brand-os">OS</span></span><span class="footer-tag">x86-64 · GPL-3.0-or-later</span></div>
    <p class="footer-note">{footer_note}</p>
    <div class="footer-links">
      <a href="https://github.com/duhaoze2007/ApenCoreOS" target="_blank" rel="noopener">GitHub ↗</a>
      <a href="https://github.com/duhaoze2007/ApenCoreOS/releases" target="_blank" rel="noopener">{footer_releases}</a>
      <a href="/api/">{footer_api}</a>
    </div>
  </div>
</footer>
<script src="/assets/docs.js?v=20261229-api"></script>
</body>
</html>
"""

LANGS = {
    "en": {
        "html_lang": "en",
        "markdown": "docs/api/README.md",
        "out": "api/index.html",
        "canonical": "https://apencoreos.jackdu.cloud/api/",
        "lang_href": "/api/zh/",
        "lang_label": "中文",
        "lang_hreflang": "zh-CN",
        "nav_overview": "Overview",
        "nav_desktop": "Desktop",
        "nav_ark": "ARK Kernel",
        "nav_verify": "Verify",
        "nav_api": "API Docs",
        "api_href": "/api/",
        "eyebrow": "DEVELOPER DOCUMENTATION",
        "subtitle": "Interfaces for services, control commands, desktop apps, kernel-module features and the ARK monitor. Build on 0.1.0 without editing the core.",
        "version_label": "Version 0.1.0",
        "source_url": "https://github.com/duhaoze2007/ApenCoreOS/blob/main/docs/api/README.md",
        "source_label": "Edit this page on GitHub",
        "back_label": "Back to site",
        "toc_label": "On this page",
        "description": "ApenCoreOS Developer and API Guide: control sockets, service files, kernel module ABI, GTK3 desktop helpers and ARK commands.",
        "footer_note": "ApenCoreOS is a prototype. Linux 6.8 LTS provides the live system's hardware layer; ARK is the separate from-scratch kernel.",
        "footer_releases": "Releases ↗",
        "footer_api": "API Docs",
    },
    "zh": {
        "html_lang": "zh-CN",
        "markdown": "docs/api/README.zh-CN.md",
        "out": "api/zh/index.html",
        "canonical": "https://apencoreos.jackdu.cloud/api/zh/",
        "lang_href": "/api/",
        "lang_label": "EN",
        "lang_hreflang": "en",
        "nav_overview": "概览",
        "nav_desktop": "桌面",
        "nav_ark": "ARK 内核",
        "nav_verify": "验证",
        "nav_api": "API 文档",
        "api_href": "/api/zh/",
        "eyebrow": "开发者文档",
        "subtitle": "面向服务、控制命令、桌面应用、内核模块功能与 ARK 监视器的接口。在不改动核心的前提下扩展 0.1.0。",
        "version_label": "版本 0.1.0",
        "source_url": "https://github.com/duhaoze2007/ApenCoreOS/blob/main/docs/api/README.zh-CN.md",
        "source_label": "在 GitHub 上编辑本页",
        "back_label": "返回首页",
        "toc_label": "本页目录",
        "description": "ApenCoreOS 开发者与 API 指南：控制 socket、服务文件、内核模块 ABI、GTK3 桌面辅助函数与 ARK 命令。",
        "footer_note": "ApenCoreOS 是一个原型。Linux 6.8 LTS 提供实时系统的硬件适配层；ARK 是独立的从零内核。",
        "footer_releases": "发布页 ↗",
        "footer_api": "API 文档",
    },
}

TARGET_BASE = "https://github.com/duhaoze2007/ApenCoreOS"


def plain_inline(text: str) -> str:
    """Strip the inline Markdown used in headings."""
    text = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", text)
    text = text.replace("`", "").replace("**", "")
    return text.strip()


def slugify(text: str, seen: dict) -> str:
    s = plain_inline(text).lower()
    s = re.sub(r"[^\w\s-]", "", s, flags=re.UNICODE)
    s = re.sub(r"\s+", "-", s)
    s = re.sub(r"-+", "-", s).strip("-")
    if not s:
        s = "section"
    n = seen.get(s, 0)
    seen[s] = n + 1
    return s if n == 0 else f"{s}-{n}"


def inline(text: str) -> str:
    """Escape and render the inline subset (code, links, bold)."""
    codes = []

    def stash(m):
        codes.append(m.group(1))
        return f"\x00{len(codes) - 1}\x00"

    text = re.sub(r"`([^`]*)`", stash, text)
    text = html.escape(text, quote=False)

    def link(m):
        label, url = m.group(1), m.group(2)
        url_attr = html.escape(url, quote=True)
        ext = ' target="_blank" rel="noopener"' if re.match(r"^https?://", url) else ""
        return f'<a href="{url_attr}"{ext}>{label}</a>'

    text = re.sub(r"\[([^\]]+)\]\(([^)\s]+)\)", link, text)
    text = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", text)

    def unstash(m):
        return "<code>" + html.escape(codes[int(m.group(1))], quote=False) + "</code>"

    return re.sub(r"\x00(\d+)\x00", unstash, text)


def is_table_start(lines, i):
    if i + 1 >= len(lines):
        return False
    if "|" not in lines[i] or "|" not in lines[i + 1]:
        return False
    return bool(re.match(r"^\s*\|?\s*:?-{2,}:?\s*(\|\s*:?-{2,}:?\s*)+\|?\s*$", lines[i + 1]))


def split_row(row: str):
    row = row.strip()
    if row.startswith("|"):
        row = row[1:]
    if row.endswith("|"):
        row = row[:-1]
    return [c.strip() for c in row.split("|")]


def render_markdown(md: str):
    lines = md.splitlines()
    out = []
    toc = []
    seen = {}
    title = None
    i = 0

    def heading(level, text):
        nonlocal title
        if level == 1 and title is None:
            title = plain_inline(text)
            return
        hid = slugify(text, seen)
        out.append(f'<h{level} id="{hid}">{inline(text)}</h{level}>')
        if level in (2, 3):
            toc.append((level, hid, plain_inline(text)))

    while i < len(lines):
        line = lines[i]
        stripped = line.strip()

        if stripped.startswith("```"):
            lang = stripped[3:].strip()
            i += 1
            code = []
            while i < len(lines) and not lines[i].strip().startswith("```"):
                code.append(lines[i])
                i += 1
            i += 1  # closing fence
            cls = f' class="language-{html.escape(lang, quote=True)}"' if lang else ""
            out.append(f"<pre><code{cls}>" + html.escape("\n".join(code), quote=False) + "</code></pre>")
            continue

        m = re.match(r"^(#{1,6})\s+(.*)$", line)
        if m:
            heading(len(m.group(1)), m.group(2).strip())
            i += 1
            continue

        if not stripped:
            i += 1
            continue

        if re.match(r"^\s*---+\s*$", line):
            out.append("<hr>")
            i += 1
            continue

        if stripped.startswith("|") and is_table_start(lines, i):
            header_cells = split_row(lines[i])
            i += 2  # header + separator
            rows = []
            while i < len(lines) and lines[i].strip().startswith("|"):
                rows.append(split_row(lines[i]))
                i += 1
            th = "".join(f"<th>{inline(c)}</th>" for c in header_cells)
            body = []
            for row in rows:
                tds = "".join(f"<td>{inline(c)}</td>" for c in row)
                body.append(f"<tr>{tds}</tr>")
            out.append('<div class="table-scroll"><table><thead><tr>' + th + "</tr></thead><tbody>" + "".join(body) + "</tbody></table></div>")
            continue

        if re.match(r"^\s*[-*]\s+", line) and not re.match(r"^\s*\*\s+\*\*", line):
            items = []
            while i < len(lines) and re.match(r"^\s*[-*]\s+", lines[i]):
                items.append(re.sub(r"^\s*[-*]\s+", "", lines[i]))
                i += 1
            out.append("<ul>" + "".join(f"<li>{inline(x)}</li>" for x in items) + "</ul>")
            continue

        if re.match(r"^\s*\d+\.\s+", line):
            items = []
            while i < len(lines) and re.match(r"^\s*\d+\.\s+", lines[i]):
                items.append(re.sub(r"^\s*\d+\.\s+", "", lines[i]))
                i += 1
            out.append("<ol>" + "".join(f"<li>{inline(x)}</li>" for x in items) + "</ol>")
            continue

        # paragraph: collect until blank or a block-level marker
        para = [line.strip()]
        i += 1
        while i < len(lines):
            nxt = lines[i]
            if not nxt.strip():
                break
            if (nxt.strip().startswith("```") or re.match(r"^#{1,6}\s+", nxt)
                    or nxt.strip().startswith("|") or re.match(r"^\s*[-*]\s+", nxt)
                    or re.match(r"^\s*\d+\.\s+", nxt) or re.match(r"^\s*---+\s*$", nxt)):
                break
            para.append(nxt.strip())
            i += 1
        out.append("<p>" + inline(" ".join(para)) + "</p>")

    if not title:
        title = "ApenCoreOS Developer & API Guide"
    if toc:
        items = []
        for level, hid, text in toc:
            items.append(f'<li class="toc-h{level}"><a href="#{hid}">{html.escape(text, quote=False)}</a></li>')
        toc_html = "<ul>" + "".join(items) + "</ul>"
    else:
        toc_html = ""
    return title, "\n".join(out), toc_html


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--site", default=str(DEFAULT_SITE), help="website source directory")
    args = ap.parse_args()
    site = Path(args.site)
    for lang, cfg in LANGS.items():
        md = (REPO / cfg["markdown"]).read_text(encoding="utf-8")
        title, content, toc = render_markdown(md)
        page = TEMPLATE.format(
            title=html.escape(title, quote=False),
            content=content,
            toc=toc,
            **{k: v for k, v in cfg.items() if k not in ("markdown", "out")},
        )
        target = site / cfg["out"]
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(page, encoding="utf-8")
        print(f"wrote {target} ({len(page)} bytes, {toc.count('<li')} TOC items)")


if __name__ == "__main__":
    main()
