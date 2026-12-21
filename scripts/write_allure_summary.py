#!/usr/bin/env python3
"""Summarize Allure 3 results as Markdown and optionally write CI metadata."""

from __future__ import annotations

import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import sys
from typing import Any

PYRAMID_LAYERS = ("module", "integration", "system")
LANGUAGE_NAMES = {
    "cpp": "C++",
    "lua": "Lua 5.1",
    "cpython3": "Python",
    "python": "Python",
}
_SPACE_RE = re.compile(r"\s+")


def _escape_md_cell(text: str, *, limit: int = 160) -> str:
    collapsed = _SPACE_RE.sub(" ", text).strip().replace("|", "\\|").replace("`", "'")
    if len(collapsed) <= limit:
        return collapsed
    return collapsed[: limit - 3].rstrip() + "..."


def _format_duration_ms(total_ms: int) -> str:
    if total_ms < 1000:
        return f"{total_ms} ms"
    seconds = total_ms / 1000.0
    if seconds < 60.0:
        return f"{seconds:.2f} s"
    minutes = int(seconds // 60)
    rem = seconds - (minutes * 60)
    return f"{minutes}m {rem:.1f}s"


def _label_map(result: dict[str, Any]) -> dict[str, str]:
    labels: dict[str, str] = {}
    for entry in result.get("labels", []):
        if isinstance(entry, dict):
            name = str(entry.get("name", "")).strip()
            value = str(entry.get("value", "")).strip()
            if name and value and name not in labels:
                labels[name] = value
    return labels


def collect_allure_stats(results_dir: Path) -> dict[str, Any]:
    statuses: Counter[str] = Counter()
    layers: Counter[str] = Counter()
    languages: Counter[str] = Counter()
    epics: dict[str, Counter[str]] = {}
    failures: list[dict[str, str]] = []
    total_duration_ms = 0
    parse_errors = 0
    result_files = sorted(results_dir.glob("*-result.json")) if results_dir.is_dir() else []

    for path in result_files:
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            parse_errors += 1
            continue
        if not isinstance(data, dict):
            parse_errors += 1
            continue

        status = str(data.get("status", "unknown")).strip().lower() or "unknown"
        statuses[status] += 1

        start = data.get("start")
        stop = data.get("stop")
        if isinstance(start, (int, float)) and isinstance(stop, (int, float)) and stop >= start:
            total_duration_ms += int(stop - start)

        labels = _label_map(data)
        raw_layer = labels.get("layer", "").lower()
        layer = raw_layer if raw_layer in PYRAMID_LAYERS else "unclassified"
        layers[layer] += 1

        raw_lang = labels.get("language", "").lower()
        lang = LANGUAGE_NAMES.get(raw_lang, labels.get("language") or "Unknown")
        languages[lang] += 1

        epic = labels.get("epic", "Unassigned")
        epic_counts = epics.setdefault(epic, Counter())
        epic_counts[status] += 1
        epic_counts["total"] += 1

        if status in ("failed", "broken"):
            details = data.get("statusDetails")
            message = ""
            if isinstance(details, dict):
                message = str(details.get("message") or details.get("trace") or "")
            failures.append(
                {
                    "name": str(data.get("name") or data.get("fullName") or path.stem),
                    "epic": epic,
                    "feature": labels.get("feature", "-"),
                    "status": status,
                    "message": message or "No status message recorded",
                }
            )

    total = sum(statuses.values())
    return {
        "results_dir": str(results_dir),
        "dir_exists": results_dir.is_dir(),
        "total": total,
        "statuses": dict(statuses),
        "duration_ms": total_duration_ms,
        "layers": dict(layers),
        "languages": dict(languages),
        "epics": {name: dict(counts) for name, counts in sorted(epics.items())},
        "failures": failures,
        "parse_errors": parse_errors,
    }


def render_markdown_summary(
    stats: dict[str, Any],
    *,
    report_url: str = "",
    checks_outcome: str = "",
    max_failures: int = 25,
) -> str:
    total = int(stats["total"])
    statuses: dict[str, int] = stats["statuses"]
    passed = statuses.get("passed", 0)
    failed = statuses.get("failed", 0)
    broken = statuses.get("broken", 0)
    skipped = statuses.get("skipped", 0)
    unknown = statuses.get("unknown", 0)
    duration = _format_duration_ms(int(stats["duration_ms"]))

    lines: list[str] = ["## Allure 3 Offline Check Summary", ""]
    if checks_outcome:
        lines.append(f"- **Offline suite outcome:** `{checks_outcome}`")
    if report_url:
        normalized_url = report_url.rstrip("/") + "/"
        lines.append(f"- **Live Allure 3 report (GitHub Pages):** [{normalized_url}]({normalized_url})")

    if total == 0:
        if not stats["dir_exists"]:
            lines.append(f"- **Status:** No `allure-results` directory produced at `{stats['results_dir']}`.")
        else:
            lines.append(f"- **Status:** Zero `*-result.json` files found in `{stats['results_dir']}`.")
        if stats["parse_errors"]:
            lines.append(f"- **Parse errors:** {stats['parse_errors']}")
        lines.append("")
        return "\n".join(lines)

    lines.extend(
        [
            f"- **Totals:** {passed} passed, {failed} failed, {broken} broken, {skipped} skipped"
            + (f", {unknown} unknown" if unknown else "")
            + f" (**{total} total**, sum of case durations: {duration})",
            "",
            "| Testing Pyramid Layer | Cases |",
            "| --- | ---: |",
        ]
    )
    layers: dict[str, int] = stats["layers"]
    for layer in PYRAMID_LAYERS:
        lines.append(f"| `{layer}` | {layers.get(layer, 0)} |")
    if layers.get("unclassified", 0) > 0:
        lines.append(f"| `unclassified` | {layers['unclassified']} |")

    languages: dict[str, int] = stats["languages"]
    if languages:
        lines.extend(["", "| Runtime | Cases |", "| --- | ---: |"])
        for lang, count in sorted(languages.items(), key=lambda item: (-item[1], item[0])):
            lines.append(f"| {lang} | {count} |")

    epics: dict[str, dict[str, int]] = stats["epics"]
    if epics:
        lines.extend(["", "| Epic | Passed | Failed / Broken | Skipped | Total |", "| --- | ---: | ---: | ---: | ---: |"])
        for epic_name, counts in epics.items():
            epic_passed = counts.get("passed", 0)
            epic_bad = counts.get("failed", 0) + counts.get("broken", 0)
            epic_skipped = counts.get("skipped", 0)
            epic_total = counts.get("total", 0)
            lines.append(
                f"| {_escape_md_cell(epic_name, limit=80)} | {epic_passed} | {epic_bad} | {epic_skipped} | {epic_total} |"
            )

    if stats["parse_errors"]:
        lines.extend(["", f"- **Warning:** Skipped {stats['parse_errors']} unreadable result JSON file(s)."])

    failures: list[dict[str, str]] = stats["failures"]
    if failures:
        lines.extend(["", "### Failed / Broken Tests", ""])
        lines.extend(["| Test | Epic / Feature | Status | Error |", "| --- | --- | --- | --- |"])
        shown = failures[: max(0, max_failures)]
        for row in shown:
            area = f"{row['epic']} / {row['feature']}"
            lines.append(
                f"| {_escape_md_cell(row['name'], limit=90)} "
                f"| {_escape_md_cell(area, limit=70)} "
                f"| `{row['status']}` "
                f"| {_escape_md_cell(row['message'], limit=160)} |"
            )
        remaining = len(failures) - len(shown)
        if remaining > 0:
            lines.append("")
            lines.append(f"_Showing {len(shown)} of {len(failures)} failing/broken tests._")

    lines.append("")
    return "\n".join(lines)


def write_ci_metadata(results_dir: Path, *, report_url: str = "") -> None:
    results_dir.mkdir(parents=True, exist_ok=True)
    env_props = "\n".join(
        [
            "Project=DoW II: Last Stand (LSS / LSSFS)",
            "OS=Windows",
            "Frameworks=GoogleTest + pytest",
            "Languages=C++17, Lua 5.1, Python",
            "Architecture=x86 (native) / Python",
            "",
        ]
    )
    (results_dir / "environment.properties").write_text(env_props, encoding="utf-8", newline="\n")

    server = os.environ.get("GITHUB_SERVER_URL", "").strip().rstrip("/")
    repo = os.environ.get("GITHUB_REPOSITORY", "").strip()
    run_id = os.environ.get("GITHUB_RUN_ID", "").strip()
    run_number = os.environ.get("GITHUB_RUN_NUMBER", "").strip()
    ref_name = os.environ.get("GITHUB_REF_NAME", "").strip()
    sha = os.environ.get("GITHUB_SHA", "").strip()
    is_gh = bool(server and repo and run_id)

    payload: dict[str, Any] = {
        "name": "GitHub Actions" if is_gh else "LSS Offline Checks (GoogleTest + pytest)",
        "type": "github" if is_gh else "local",
        "buildOrder": int(run_number) if run_number.isdigit() else 1,
    }
    if is_gh:
        parts = [f"Run #{run_number or run_id}"]
        if ref_name:
            parts.append(ref_name)
        if sha:
            parts.append(sha[:7])
        payload["buildName"] = " - ".join(parts)
        payload["buildUrl"] = f"{server}/{repo}/actions/runs/{run_id}"
    else:
        payload["buildName"] = "local"
    if report_url.strip():
        payload["reportUrl"] = report_url.strip().rstrip("/") + "/"

    (results_dir / "executor.json").write_text(
        json.dumps(payload, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results-dir", required=True, type=Path)
    parser.add_argument("--summary-file", type=Path, default=None)
    parser.add_argument("--report-url", default="")
    parser.add_argument("--checks-outcome", default="")
    parser.add_argument("--write-ci-metadata", action="store_true")
    parser.add_argument("--max-failures", type=int, default=25)
    args = parser.parse_args(argv)

    if args.write_ci_metadata:
        write_ci_metadata(args.results_dir, report_url=args.report_url)

    stats = collect_allure_stats(args.results_dir)
    markdown = render_markdown_summary(
        stats,
        report_url=args.report_url,
        checks_outcome=args.checks_outcome,
        max_failures=args.max_failures,
    )

    if args.summary_file is not None:
        args.summary_file.parent.mkdir(parents=True, exist_ok=True)
        existing = args.summary_file.exists() and args.summary_file.stat().st_size > 0
        with args.summary_file.open("a", encoding="utf-8", newline="\n") as handle:
            if existing:
                handle.write("\n")
            handle.write(markdown)
    elif not args.write_ci_metadata:
        sys.stdout.write(markdown)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
