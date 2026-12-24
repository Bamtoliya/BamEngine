#!/usr/bin/env python3
"""BamEngine 2-Layer Ontology & Lightweight SQLite Code Structure Index CLI.

Layer 1: Curated domain ontology (Docs/Ontology/domain_ontology.json)
Layer 2: Fast local SQLite structural index (.bam/ontology.db) built with
         Python standard library only (no external packages required).

Usage examples:
    python Tools/Ontology/bam_ontology.py validate
    python Tools/Ontology/bam_ontology.py build
    python Tools/Ontology/bam_ontology.py update
    python Tools/Ontology/bam_ontology.py query "렌더 패스"
    python Tools/Ontology/bam_ontology.py query "Scene 직렬화" --json
    python Tools/Ontology/bam_ontology.py concept render_graph
    python Tools/Ontology/bam_ontology.py deps TransformComponent
    python Tools/Ontology/bam_ontology.py path editor_imgui_panels rhi_backends
    python Tools/Ontology/bam_ontology.py stats
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sqlite3
import sys
import time
from collections import defaultdict, deque
from dataclasses import dataclass
from pathlib import Path
from typing import Any

SCHEMA_VERSION = 1
AUTO_UPDATE_TTL_SEC = 3.0

CODE_SCAN_ROOTS = (
    "Engine/Source",
    "Editor/Source",
    "Client/Source",
    "Plugins",
    "Projects/Reflection/include",
    "Projects/Archive/include",
    "Projects/ReflectionArchive/include",
    "Projects/ReflectionEnTT/include",
    "Projects/Plugins",
    "Projects/GameModule",
    "Engine/Resources/Shader",
)

DOC_SCAN_ROOTS = ("Docs",)

CODE_EXTS = {".h", ".hpp", ".inl", ".cpp", ".cc", ".cxx", ".hlsl", ".hlsli"}
HEADER_EXTS = {".h", ".hpp", ".inl", ".hlsli"}
DOC_EXTS = {".md"}

SKIP_DIR_NAMES = {
    ".git",
    ".vs",
    ".vscode",
    ".bam",
    "out",
    "build",
    "vcpkg",
    "node_modules",
    "ThirdParty",
    "Generated",
    "__pycache__",
    "dependencies",
    "dist",
    "bin",
    "spirv",
    "Saved",
    "Logs",
    "Temp",
}

BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
LINE_COMMENT_RE = re.compile(r"//[^\n]*")
INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)
HEADING_RE = re.compile(r"^(#{1,3})\s+(.+?)\s*$", re.MULTILINE)

REFLECT_ATTR_RE = re.compile(r"\b(CLASS|STRUCT|ENUM)\s*\(([^)]*)\)")
REFLECT_BODY_RE = re.compile(r"\bREFLECT_(?:BODY|CLASS)\s*\(")

# Matches C++ class/struct/enum class declarations while handling export macros and attributes.
TYPE_DECL_RE = re.compile(
    r"(?m)^[ \t]*(?!friend\b|template\b|typedef\b|using\b)"
    r"(?P<kind>enum\s+class|enum|class|struct)\s+"
    r"(?:(?:alignas\s*\([^)]*\)|\[\[[^\]]*\]\]|[A-Z][A-Z0-9_]*_API|BAM_[A-Z0-9_]*)\s+)*"
    r"(?P<name>[A-Za-z_][A-Za-z0-9_]*)"
    r"(?:\s+final)?"
    r"(?:\s*:\s*(?P<bases>[^{;]+))?"
    r"\s*(?P<term>[{;])"
)

BASE_CLEAN_RE = re.compile(r"\b(?:public|protected|private|virtual)\b")
TOKEN_SPLIT_RE = re.compile(r"[^\w가-힣]+")


def configure_stdio() -> None:
    for stream in (sys.stdout, sys.stderr):
        reconfigure = getattr(stream, "reconfigure", None)
        if callable(reconfigure):
            try:
                reconfigure(encoding="utf-8", errors="replace")
            except Exception:
                pass


def default_repo_root() -> Path:
    return Path(__file__).resolve().parents[2]


def to_posix(rel: Path) -> str:
    return rel.as_posix()


def strip_cpp_comments_keep_lines(text: str) -> str:
    def _block_repl(match: re.Match[str]) -> str:
        return "\n" * match.group(0).count("\n")

    no_block = BLOCK_COMMENT_RE.sub(_block_repl, text)
    return LINE_COMMENT_RE.sub("", no_block)


def infer_layer(rel_path: str) -> str:
    if rel_path.startswith("Engine/"):
        return "engine"
    if rel_path.startswith("Editor/") or rel_path.startswith("Tools/"):
        return "editor"
    if rel_path.startswith("Client/") or rel_path.startswith("Projects/GameModule/"):
        return "client"
    if rel_path.startswith("Plugins/") or rel_path.startswith("Projects/Plugins/"):
        return "plugins"
    if rel_path.startswith("Projects/"):
        return "independent"
    if rel_path.startswith("Docs/"):
        return "docs"
    return "other"


def infer_subsystem(rel_path: str) -> str:
    parts = rel_path.split("/")
    if rel_path.startswith("Engine/Source/") and len(parts) >= 3:
        if parts[2] in ("Render", "Core", "World") and len(parts) >= 4 and parts[3] not in ("Public", "Private"):
            return f"Engine/{parts[2]}/{parts[3]}"
        return f"Engine/{parts[2]}"
    if rel_path.startswith("Editor/Source/") and len(parts) >= 3:
        if parts[2] == "ImGui" and len(parts) >= 4 and parts[3] not in ("Public", "Private"):
            return f"Editor/ImGui/{parts[3]}"
        return f"Editor/{parts[2]}"
    if rel_path.startswith("Client/Source/") and len(parts) >= 3:
        return f"Client/{parts[2]}"
    if rel_path.startswith("Plugins/") and len(parts) >= 2:
        return f"Plugins/{parts[1]}"
    if rel_path.startswith("Projects/") and len(parts) >= 2:
        return f"Projects/{parts[1]}"
    if rel_path.startswith("Docs/") and len(parts) >= 2:
        return f"Docs/{parts[1]}"
    return parts[0] if parts else "Unknown"


def load_ontology(ontology_path: Path) -> dict[str, Any]:
    return json.loads(ontology_path.read_text(encoding="utf-8"))


class ConceptMatcher:
    """Assigns the most specific domain concept to a repo-relative path via longest-prefix match."""

    def __init__(self, ontology: dict[str, Any]) -> None:
        self.exact_docs: dict[str, str] = {}
        self.exact_entries: dict[str, str] = {}
        self.prefix_rules: list[tuple[str, str]] = []

        for concept in ontology.get("concepts", []):
            cid = concept["id"]
            for doc in concept.get("docs", []):
                self.exact_docs.setdefault(doc.strip("/"), cid)
            for entry in concept.get("entry_files", []):
                self.exact_entries.setdefault(entry.strip("/"), cid)
            for root in concept.get("code_roots", []):
                norm = root.strip("/")
                if norm:
                    self.prefix_rules.append((norm, cid))

        self.prefix_rules.sort(key=lambda item: len(item[0]), reverse=True)

    def match(self, rel_path: str) -> str:
        if rel_path in self.exact_entries:
            return self.exact_entries[rel_path]
        if rel_path in self.exact_docs:
            return self.exact_docs[rel_path]
        for prefix, cid in self.prefix_rules:
            if rel_path == prefix or rel_path.startswith(prefix + "/"):
                return cid
        return ""


@dataclass
class ParsedFile:
    rel_path: str
    kind: str
    layer: str
    subsystem: str
    concept_id: str
    mtime_ns: int
    size_bytes: int
    title: str
    symbols: list[tuple[str, str, int, int, str, str]]  # (name, kind, line, is_reflected, reflection_tag, bases_str)
    includes: list[str]
    bases: list[tuple[str, str]]  # (child_symbol, base_symbol)


def parse_base_names(raw_bases: str) -> list[str]:
    cleaned = BASE_CLEAN_RE.sub("", raw_bases)
    # Remove simple template argument lists to isolate base type identifier.
    out: list[str] = []
    depth = 0
    buf: list[str] = []
    for ch in cleaned:
        if ch == "<":
            depth += 1
        elif ch == ">" and depth > 0:
            depth -= 1
        elif ch == "," and depth == 0:
            item = "".join(buf).strip()
            if item:
                out.append(item.split("::")[-1].strip())
            buf = []
        elif depth == 0:
            buf.append(ch)
    tail = "".join(buf).strip()
    if tail:
        out.append(tail.split("::")[-1].strip())
    return [b for b in out if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", b)]


def classify_symbol_kind(raw_kind: str, name: str, reflection_tag: str) -> str:
    if raw_kind.startswith("enum"):
        return "enum"
    if "COMPONENT" in reflection_tag or name.endswith("Component"):
        return "component"
    if name.endswith("System"):
        return "system"
    if name.endswith("Panel"):
        return "panel"
    if name.endswith("Manager"):
        return "manager"
    if name.endswith("Interface"):
        return "interface"
    return raw_kind


def parse_code_file(abs_path: Path, rel_path: str, concept_id: str, stat_res: os.stat_result) -> ParsedFile:
    try:
        raw_text = abs_path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        raw_text = ""

    clean_text = strip_cpp_comments_keep_lines(raw_text)
    includes = INCLUDE_RE.findall(clean_text)

    symbols: list[tuple[str, str, int, int, str, str]] = []
    bases_edges: list[tuple[str, str]] = []

    if abs_path.suffix.lower() in {".h", ".hpp", ".inl", ".cpp", ".cc", ".cxx"}:
        lines = clean_text.splitlines()
        for match in TYPE_DECL_RE.finditer(clean_text):
            if match.group("term") != "{":
                continue
            raw_kind = " ".join(match.group("kind").split())
            name = match.group("name")
            line_no = clean_text.count("\n", 0, match.start()) + 1

            # Inspect up to 4 preceding lines for CLASS/STRUCT/ENUM reflection macro.
            lookback_start = max(0, line_no - 5)
            lookback = "\n".join(lines[lookback_start : line_no - 1])
            ref_match = REFLECT_ATTR_RE.search(lookback)
            reflection_tag = ""
            is_reflected = 0
            if ref_match:
                is_reflected = 1
                args = " ".join(ref_match.group(2).split())
                reflection_tag = f"{ref_match.group(1)}({args})" if args else ref_match.group(1)

            # Also check up to 4 lines inside the body for REFLECT_BODY() / REFLECT_CLASS().
            if not is_reflected:
                lookahead = "\n".join(lines[line_no - 1 : min(len(lines), line_no + 5)])
                if REFLECT_BODY_RE.search(lookahead):
                    is_reflected = 1
                    reflection_tag = "REFLECT_BODY"

            raw_bases = match.group("bases") or ""
            base_list = parse_base_names(raw_bases) if (raw_bases and not raw_kind.startswith("enum")) else []
            for base in base_list:
                bases_edges.append((name, base))

            sym_kind = classify_symbol_kind(raw_kind, name, reflection_tag)
            symbols.append((name, sym_kind, line_no, is_reflected, reflection_tag, ", ".join(base_list)))

    kind = "shader" if abs_path.suffix.lower() in {".hlsl", ".hlsli"} else (
        "header" if abs_path.suffix.lower() in HEADER_EXTS else "source"
    )
    return ParsedFile(
        rel_path=rel_path,
        kind=kind,
        layer=infer_layer(rel_path),
        subsystem=infer_subsystem(rel_path),
        concept_id=concept_id,
        mtime_ns=stat_res.st_mtime_ns,
        size_bytes=stat_res.st_size,
        title="",
        symbols=symbols,
        includes=includes,
        bases=bases_edges,
    )


def parse_doc_file(abs_path: Path, rel_path: str, concept_id: str, stat_res: os.stat_result) -> ParsedFile:
    try:
        raw_text = abs_path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        raw_text = ""

    title = abs_path.stem
    symbols: list[tuple[str, str, int, int, str, str]] = []
    for match in HEADING_RE.finditer(raw_text):
        level = len(match.group(1))
        heading = match.group(2).strip()
        line_no = raw_text.count("\n", 0, match.start()) + 1
        if level == 1 and title == abs_path.stem:
            title = heading
        if level <= 2:
            symbols.append((heading, "doc_heading", line_no, 0, f"H{level}", ""))

    return ParsedFile(
        rel_path=rel_path,
        kind="doc",
        layer="docs",
        subsystem=infer_subsystem(rel_path),
        concept_id=concept_id,
        mtime_ns=stat_res.st_mtime_ns,
        size_bytes=stat_res.st_size,
        title=title,
        symbols=symbols,
        includes=[],
        bases=[],
    )


def discover_corpus_files(repo_root: Path) -> list[tuple[Path, str, bool]]:
    """Returns list of (abs_path, rel_posix_path, is_doc)."""
    discovered: dict[str, tuple[Path, str, bool]] = {}

    def _walk(root_rel: str, allowed_exts: set[str], is_doc: bool) -> None:
        base = repo_root / root_rel
        if not base.exists():
            return
        for dirpath, dirnames, filenames in os.walk(base):
            dirnames[:] = [d for d in dirnames if d not in SKIP_DIR_NAMES]
            for fname in filenames:
                ext = Path(fname).suffix.lower()
                if ext not in allowed_exts:
                    continue
                abs_p = Path(dirpath) / fname
                rel_p = to_posix(abs_p.relative_to(repo_root))
                discovered[rel_p] = (abs_p, rel_p, is_doc)

    for root in CODE_SCAN_ROOTS:
        _walk(root, CODE_EXTS, False)
    for root in DOC_SCAN_ROOTS:
        _walk(root, DOC_EXTS, True)

    return [discovered[k] for k in sorted(discovered)]


def init_schema(conn: sqlite3.Connection) -> bool:
    conn.executescript(
        """
        PRAGMA journal_mode = WAL;
        PRAGMA synchronous = NORMAL;

        CREATE TABLE IF NOT EXISTS meta (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS concepts (
            id TEXT PRIMARY KEY,
            name TEXT NOT NULL,
            layer TEXT NOT NULL,
            summary TEXT NOT NULL,
            aliases_json TEXT NOT NULL,
            code_roots_json TEXT NOT NULL,
            entry_files_json TEXT NOT NULL,
            docs_json TEXT NOT NULL,
            invariants_json TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS concept_relations (
            source_id TEXT NOT NULL,
            relation_type TEXT NOT NULL,
            target_id TEXT NOT NULL,
            PRIMARY KEY (source_id, relation_type, target_id)
        );

        CREATE TABLE IF NOT EXISTS files (
            path TEXT PRIMARY KEY,
            kind TEXT NOT NULL,
            layer TEXT NOT NULL,
            subsystem TEXT NOT NULL,
            concept_id TEXT NOT NULL,
            mtime_ns INTEGER NOT NULL,
            size_bytes INTEGER NOT NULL,
            title TEXT NOT NULL
        );
        CREATE INDEX IF NOT EXISTS idx_files_concept ON files(concept_id);
        CREATE INDEX IF NOT EXISTS idx_files_subsystem ON files(subsystem);

        CREATE TABLE IF NOT EXISTS symbols (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            name TEXT NOT NULL,
            kind TEXT NOT NULL,
            file_path TEXT NOT NULL,
            line INTEGER NOT NULL,
            concept_id TEXT NOT NULL,
            is_reflected INTEGER NOT NULL,
            reflection_tag TEXT NOT NULL,
            bases TEXT NOT NULL
        );
        CREATE INDEX IF NOT EXISTS idx_symbols_name ON symbols(name);
        CREATE INDEX IF NOT EXISTS idx_symbols_file ON symbols(file_path);
        CREATE INDEX IF NOT EXISTS idx_symbols_concept ON symbols(concept_id);

        CREATE TABLE IF NOT EXISTS file_includes (
            src_path TEXT NOT NULL,
            include_target TEXT NOT NULL,
            resolved_path TEXT NOT NULL
        );
        CREATE INDEX IF NOT EXISTS idx_includes_src ON file_includes(src_path);
        CREATE INDEX IF NOT EXISTS idx_includes_target ON file_includes(include_target);
        CREATE INDEX IF NOT EXISTS idx_includes_resolved ON file_includes(resolved_path);

        CREATE TABLE IF NOT EXISTS symbol_bases (
            child_symbol TEXT NOT NULL,
            child_file TEXT NOT NULL,
            base_symbol TEXT NOT NULL
        );
        CREATE INDEX IF NOT EXISTS idx_bases_child ON symbol_bases(child_symbol);
        CREATE INDEX IF NOT EXISTS idx_bases_base ON symbol_bases(base_symbol);
        """
    )

    try:
        conn.execute(
            """
            CREATE VIRTUAL TABLE IF NOT EXISTS fts_search USING fts5(
                entity_type UNINDEXED,
                entity_key UNINDEXED,
                concept_id UNINDEXED,
                title,
                body,
                tokenize = 'unicode61'
            )
            """
        )
        return True
    except sqlite3.OperationalError:
        return False


def store_concepts(conn: sqlite3.Connection, ontology: dict[str, Any]) -> None:
    conn.execute("DELETE FROM concepts")
    conn.execute("DELETE FROM concept_relations")

    for c in ontology.get("concepts", []):
        conn.execute(
            """
            INSERT INTO concepts (
                id, name, layer, summary, aliases_json, code_roots_json,
                entry_files_json, docs_json, invariants_json
            ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
            """,
            (
                c["id"],
                c["name"],
                c["layer"],
                c["summary"],
                json.dumps(c.get("aliases", []), ensure_ascii=False),
                json.dumps(c.get("code_roots", []), ensure_ascii=False),
                json.dumps(c.get("entry_files", []), ensure_ascii=False),
                json.dumps(c.get("docs", []), ensure_ascii=False),
                json.dumps(c.get("invariants", []), ensure_ascii=False),
            ),
        )
        relations = c.get("relations", {})
        for rel_type in ("depends_on", "used_by"):
            for target in relations.get(rel_type, []):
                conn.execute(
                    "INSERT OR IGNORE INTO concept_relations (source_id, relation_type, target_id) VALUES (?, ?, ?)",
                    (c["id"], rel_type, target),
                )


def resolve_includes_in_db(conn: sqlite3.Connection) -> None:
    rows = conn.execute("SELECT path, layer, subsystem FROM files WHERE kind IN ('header', 'shader')").fetchall()
    by_basename: dict[str, list[tuple[str, str, str]]] = defaultdict(list)
    all_paths: set[str] = set()
    for path, layer, subsystem in rows:
        all_paths.add(path)
        by_basename[Path(path).name].append((path, layer, subsystem))

    file_meta = {
        path: (layer, subsystem)
        for path, layer, subsystem in conn.execute("SELECT path, layer, subsystem FROM files").fetchall()
    }

    inc_rows = conn.execute("SELECT rowid, src_path, include_target FROM file_includes").fetchall()
    updates: list[tuple[str, int]] = []

    for rowid, src_path, target in inc_rows:
        norm_target = target.replace("\\", "/")
        resolved = ""
        if norm_target in all_paths:
            resolved = norm_target
        else:
            basename = Path(norm_target).name
            candidates = by_basename.get(basename, [])
            if len(candidates) == 1:
                resolved = candidates[0][0]
            elif len(candidates) > 1:
                # 1. Exact path suffix match
                suffix_matches = [c[0] for c in candidates if c[0].endswith("/" + norm_target)]
                if len(suffix_matches) == 1:
                    resolved = suffix_matches[0]
                else:
                    src_layer, src_sub = file_meta.get(src_path, ("", ""))
                    same_sub = [c[0] for c in candidates if c[2] == src_sub]
                    if same_sub:
                        resolved = same_sub[0]
                    else:
                        same_layer = [c[0] for c in candidates if c[1] == src_layer]
                        resolved = same_layer[0] if same_layer else candidates[0][0]
        updates.append((resolved, rowid))

    conn.executemany("UPDATE file_includes SET resolved_path = ? WHERE rowid = ?", updates)


def rebuild_fts(conn: sqlite3.Connection) -> None:
    try:
        conn.execute("DELETE FROM fts_search")
    except sqlite3.OperationalError:
        return

    fts_rows: list[tuple[str, str, str, str, str]] = []

    for row in conn.execute("SELECT id, name, summary, aliases_json, entry_files_json, invariants_json FROM concepts"):
        cid, name, summary, aliases_j, entries_j, inv_j = row
        aliases = " ".join(json.loads(aliases_j))
        entries = " ".join(Path(p).stem for p in json.loads(entries_j))
        invariants = " ".join(json.loads(inv_j))
        fts_rows.append(("concept", cid, cid, f"{name} {aliases}", f"{summary} {entries} {invariants}"))

    doc_headings: dict[str, list[str]] = defaultdict(list)
    for name, file_path in conn.execute("SELECT name, file_path FROM symbols WHERE kind = 'doc_heading'"):
        doc_headings[file_path].append(name)

    for path, title, concept_id, subsystem in conn.execute(
        "SELECT path, title, concept_id, subsystem FROM files WHERE kind = 'doc'"
    ):
        headings = " ".join(doc_headings.get(path, []))
        fts_rows.append(("doc", path, concept_id, f"{title} {Path(path).stem}", f"{headings} {subsystem} {path}"))

    for name, kind, file_path, concept_id, reflection_tag, bases in conn.execute(
        "SELECT name, kind, file_path, concept_id, reflection_tag, bases FROM symbols WHERE kind != 'doc_heading'"
    ):
        fts_rows.append(("symbol", f"{name}@{file_path}", concept_id, name, f"{kind} {reflection_tag} {bases} {file_path}"))

    conn.executemany(
        "INSERT INTO fts_search (entity_type, entity_key, concept_id, title, body) VALUES (?, ?, ?, ?, ?)",
        fts_rows,
    )


def upsert_parsed_file(conn: sqlite3.Connection, pf: ParsedFile) -> None:
    conn.execute("DELETE FROM symbols WHERE file_path = ?", (pf.rel_path,))
    conn.execute("DELETE FROM file_includes WHERE src_path = ?", (pf.rel_path,))
    conn.execute("DELETE FROM symbol_bases WHERE child_file = ?", (pf.rel_path,))

    conn.execute(
        """
        INSERT OR REPLACE INTO files (
            path, kind, layer, subsystem, concept_id, mtime_ns, size_bytes, title
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?)
        """,
        (pf.rel_path, pf.kind, pf.layer, pf.subsystem, pf.concept_id, pf.mtime_ns, pf.size_bytes, pf.title),
    )

    if pf.symbols:
        conn.executemany(
            """
            INSERT INTO symbols (
                name, kind, file_path, line, concept_id, is_reflected, reflection_tag, bases
            ) VALUES (?, ?, ?, ?, ?, ?, ?, ?)
            """,
            [
                (name, kind, pf.rel_path, line, pf.concept_id, is_ref, ref_tag, bases)
                for name, kind, line, is_ref, ref_tag, bases in pf.symbols
            ],
        )

    if pf.includes:
        conn.executemany(
            "INSERT INTO file_includes (src_path, include_target, resolved_path) VALUES (?, ?, '')",
            [(pf.rel_path, inc) for inc in pf.includes],
        )

    if pf.bases:
        conn.executemany(
            "INSERT INTO symbol_bases (child_symbol, child_file, base_symbol) VALUES (?, ?, ?)",
            [(child, pf.rel_path, base) for child, base in pf.bases],
        )


def build_or_update(repo_root: Path, ontology_path: Path, db_path: Path, incremental: bool) -> dict[str, Any]:
    started = time.perf_counter()
    ontology = load_ontology(ontology_path)
    matcher = ConceptMatcher(ontology)

    db_path.parent.mkdir(parents=True, exist_ok=True)
    if not incremental and db_path.exists():
        db_path.unlink()

    ontology_mtime_ns = ontology_path.stat().st_mtime_ns if ontology_path.exists() else 0
    conn = sqlite3.connect(str(db_path), timeout=5.0)
    has_fts = init_schema(conn)

    corpus = discover_corpus_files(repo_root)
    existing: dict[str, tuple[int, int, str]] = {}
    prev_ontology_mtime_ns = -1
    if incremental:
        existing = {
            path: (mtime_ns, size_bytes, concept_id)
            for path, mtime_ns, size_bytes, concept_id in conn.execute(
                "SELECT path, mtime_ns, size_bytes, concept_id FROM files"
            ).fetchall()
        }
        row = conn.execute("SELECT value FROM meta WHERE key = 'ontology_mtime_ns'").fetchone()
        if row:
            try:
                prev_ontology_mtime_ns = int(row[0])
            except ValueError:
                prev_ontology_mtime_ns = -1

    ontology_changed = (not incremental) or (ontology_mtime_ns != prev_ontology_mtime_ns)
    if ontology_changed:
        store_concepts(conn, ontology)

    seen_paths: set[str] = set()
    parsed_count = 0
    skipped_count = 0

    with conn:
        for abs_p, rel_p, is_doc in corpus:
            seen_paths.add(rel_p)
            try:
                st = abs_p.stat()
            except OSError:
                continue
            cid = matcher.match(rel_p)
            prev = existing.get(rel_p)
            if incremental and prev and prev[0] == st.st_mtime_ns and prev[1] == st.st_size and prev[2] == cid:
                skipped_count += 1
                continue

            pf = parse_doc_file(abs_p, rel_p, cid, st) if is_doc else parse_code_file(abs_p, rel_p, cid, st)
            upsert_parsed_file(conn, pf)
            parsed_count += 1

        deleted_paths = [p for p in existing if p not in seen_paths]
        for del_p in deleted_paths:
            conn.execute("DELETE FROM files WHERE path = ?", (del_p,))
            conn.execute("DELETE FROM symbols WHERE file_path = ?", (del_p,))
            conn.execute("DELETE FROM file_includes WHERE src_path = ?", (del_p,))
            conn.execute("DELETE FROM symbol_bases WHERE child_file = ?", (del_p,))

        if parsed_count > 0 or deleted_paths or not incremental:
            resolve_includes_in_db(conn)
        if parsed_count > 0 or deleted_paths or ontology_changed or not incremental:
            if has_fts:
                rebuild_fts(conn)

        conn.execute("INSERT OR REPLACE INTO meta (key, value) VALUES ('schema_version', ?)", (str(SCHEMA_VERSION),))
        conn.execute("INSERT OR REPLACE INTO meta (key, value) VALUES ('built_at', ?)", (time.strftime("%Y-%m-%d %H:%M:%S"),))
        conn.execute("INSERT OR REPLACE INTO meta (key, value) VALUES ('repo_root', ?)", (str(repo_root),))
        conn.execute("INSERT OR REPLACE INTO meta (key, value) VALUES ('ontology_mtime_ns', ?)", (str(ontology_mtime_ns),))
        conn.execute("INSERT OR REPLACE INTO meta (key, value) VALUES ('last_checked_ts', ?)", (f"{time.time():.3f}",))

    elapsed = time.perf_counter() - started
    total_files = conn.execute("SELECT COUNT(*) FROM files").fetchone()[0]
    total_symbols = conn.execute("SELECT COUNT(*) FROM symbols WHERE kind != 'doc_heading'").fetchone()[0]
    total_includes = conn.execute("SELECT COUNT(*) FROM file_includes").fetchone()[0]
    resolved_includes = conn.execute("SELECT COUNT(*) FROM file_includes WHERE resolved_path != ''").fetchone()[0]
    conn.close()

    return {
        "mode": "update" if incremental else "build",
        "elapsed_sec": round(elapsed, 3),
        "db_path": str(db_path),
        "parsed_files": parsed_count,
        "skipped_files": skipped_count,
        "deleted_files": len(deleted_paths) if incremental else 0,
        "total_files": total_files,
        "total_symbols": total_symbols,
        "total_includes": total_includes,
        "resolved_includes": resolved_includes,
        "fts_enabled": has_fts,
    }


def validate_ontology(repo_root: Path, ontology_path: Path) -> dict[str, Any]:
    errors: list[str] = []
    warnings: list[str] = []

    if not ontology_path.exists():
        return {"ok": False, "errors": [f"Ontology file not found: {ontology_path}"], "warnings": []}

    try:
        ontology = load_ontology(ontology_path)
    except json.JSONDecodeError as exc:
        return {"ok": False, "errors": [f"Invalid JSON: {exc}"], "warnings": []}

    layers = ontology.get("layers", {})
    concepts = ontology.get("concepts", [])
    concept_ids = {c.get("id") for c in concepts if isinstance(c, dict) and c.get("id")}

    if len(concept_ids) != len(concepts):
        errors.append("Duplicate or missing concept 'id' detected.")

    for c in concepts:
        cid = c.get("id", "<missing>")
        layer = c.get("layer", "")
        if layer not in layers:
            errors.append(f"[{cid}] Unknown layer '{layer}'")

        for field in ("name", "summary"):
            if not c.get(field):
                errors.append(f"[{cid}] Missing required field '{field}'")

        for root in c.get("code_roots", []):
            if not (repo_root / root).exists():
                errors.append(f"[{cid}] Missing code_root: {root}")

        for entry in c.get("entry_files", []):
            if not (repo_root / entry).is_file():
                errors.append(f"[{cid}] Missing entry_file: {entry}")

        for doc in c.get("docs", []):
            if not (repo_root / doc).is_file():
                errors.append(f"[{cid}] Missing doc: {doc}")

        relations = c.get("relations", {})
        for rel_type in ("depends_on", "used_by"):
            for target in relations.get(rel_type, []):
                if target not in concept_ids:
                    errors.append(f"[{cid}] Unknown relation target '{target}' in {rel_type}")

    # Warn about unmapped top-level modules under Engine/Source and Editor/Source.
    matcher = ConceptMatcher(ontology)
    for base_rel in ("Engine/Source", "Editor/Source"):
        base_dir = repo_root / base_rel
        if not base_dir.exists():
            continue
        for child in sorted(base_dir.iterdir()):
            if not child.is_dir() or child.name in SKIP_DIR_NAMES:
                continue
            rel = f"{base_rel}/{child.name}"
            if not matcher.match(rel):
                warnings.append(f"Unmapped subsystem directory: {rel}")

    return {
        "ok": len(errors) == 0,
        "concept_count": len(concepts),
        "layer_count": len(layers),
        "errors": errors,
        "warnings": warnings,
    }


def open_db(db_path: Path) -> sqlite3.Connection:
    if not db_path.exists():
        raise FileNotFoundError(
            f"Index database not found at '{db_path}'. Run 'python Tools/Ontology/bam_ontology.py build' first."
        )
    conn = sqlite3.connect(str(db_path), timeout=5.0)
    conn.row_factory = sqlite3.Row
    return conn


def ensure_fresh_index(repo_root: Path, ontology_path: Path, db_path: Path, auto_update: bool) -> None:
    """Lazily builds or incrementally refreshes the SQLite index before read commands."""
    if not auto_update:
        return
    if not ontology_path.exists():
        return
    try:
        if not db_path.exists():
            build_or_update(repo_root, ontology_path, db_path, incremental=False)
            return

        conn = sqlite3.connect(str(db_path), timeout=2.0)
        try:
            meta = dict(conn.execute("SELECT key, value FROM meta").fetchall())
        finally:
            conn.close()

        if meta.get("schema_version") != str(SCHEMA_VERSION):
            build_or_update(repo_root, ontology_path, db_path, incremental=False)
            return

        ont_mtime = ontology_path.stat().st_mtime_ns
        saved_ont_mtime = int(meta.get("ontology_mtime_ns", "-1"))
        last_checked = float(meta.get("last_checked_ts", "0"))
        if ont_mtime != saved_ont_mtime or (time.time() - last_checked) >= AUTO_UPDATE_TTL_SEC:
            build_or_update(repo_root, ontology_path, db_path, incremental=True)
    except (sqlite3.OperationalError, OSError, ValueError):
        # If another process holds a write lock or DB is read-only, fall back to reading existing DB.
        return


def tokenize_query(raw_query: str) -> list[str]:
    tokens = [t.strip().lower() for t in TOKEN_SPLIT_RE.split(raw_query) if t.strip()]
    return list(dict.fromkeys(tokens))


def run_query(db_path: Path, raw_query: str, limit: int, layer_filter: str | None, concept_filter: str | None) -> dict[str, Any]:
    conn = open_db(db_path)
    tokens = tokenize_query(raw_query)
    if not tokens:
        conn.close()
        return {"query": raw_query, "concepts": [], "docs": [], "symbols": [], "symbols_source": "direct"}

    phrase_low = " ".join(tokens)
    # Ignore 1-character tokens for loose substring matching when longer tokens exist
    # (prevents Korean particles/short chars like "키" matching "패키징", "아키텍처", "키네마틱").
    long_tokens = [t for t in tokens if len(t) >= 2]
    match_tokens = long_tokens if long_tokens else tokens

    # 1. Score concepts directly (works cleanly for Korean + English + substring/alias matches).
    concept_hits: list[tuple[int, dict[str, Any]]] = []
    for row in conn.execute("SELECT * FROM concepts").fetchall():
        if layer_filter and row["layer"] != layer_filter:
            continue
        if concept_filter and row["id"] != concept_filter:
            continue

        aliases = json.loads(row["aliases_json"])
        entry_files = json.loads(row["entry_files_json"])
        docs = json.loads(row["docs_json"])
        invariants = json.loads(row["invariants_json"])

        cid_low = row["id"].lower()
        name_low = row["name"].lower()
        alias_lows = [a.lower() for a in aliases]
        summary_low = row["summary"].lower()
        entry_low = " ".join(entry_files).lower()

        score = 0
        if phrase_low in alias_lows or phrase_low == cid_low:
            score += 18
        elif any(phrase_low in a for a in alias_lows if len(phrase_low) >= 2):
            score += 10

        for tok in match_tokens:
            if tok == cid_low or tok in alias_lows:
                score += 12
            elif any(tok in a or (len(a) >= 2 and a in tok) for a in alias_lows):
                score += 7
            if tok in name_low:
                score += 6
            if tok in summary_low:
                score += 4
            if tok in entry_low:
                score += 3

        if score > 0:
            rels = conn.execute(
                "SELECT relation_type, target_id FROM concept_relations WHERE source_id = ?",
                (row["id"],),
            ).fetchall()
            rel_map: dict[str, list[str]] = defaultdict(list)
            for r in rels:
                rel_map[r["relation_type"]].append(r["target_id"])

            concept_hits.append(
                (
                    score,
                    {
                        "id": row["id"],
                        "name": row["name"],
                        "layer": row["layer"],
                        "score": score,
                        "summary": row["summary"],
                        "entry_files": entry_files,
                        "docs": docs,
                        "invariants": invariants,
                        "relations": dict(rel_map),
                    },
                )
            )

    concept_hits.sort(key=lambda x: (-x[0], x[1]["id"]))
    top_concepts = [item for _, item in concept_hits[: max(3, min(limit, 5))]]
    top_concept_ids = {c["id"] for c in top_concepts}

    # 2. Search symbols (exact/prefix/substring match + concept boost).
    sym_conditions = []
    sym_params: list[Any] = []
    for tok in match_tokens:
        sym_conditions.append("(LOWER(name) LIKE ? OR LOWER(file_path) LIKE ? OR LOWER(reflection_tag) LIKE ?)")
        like = f"%{tok}%"
        sym_params.extend([like, like, like])

    sym_sql = f"SELECT name, kind, file_path, line, concept_id, is_reflected, reflection_tag, bases FROM symbols WHERE kind != 'doc_heading' AND ({' OR '.join(sym_conditions)})"
    if concept_filter:
        sym_sql += " AND concept_id = ?"
        sym_params.append(concept_filter)

    sym_scored: list[tuple[int, dict[str, Any]]] = []
    for row in conn.execute(sym_sql, sym_params).fetchall():
        if layer_filter and infer_layer(row["file_path"]) != layer_filter:
            continue
        name_low = row["name"].lower()
        path_low = row["file_path"].lower()
        score = 0
        for tok in match_tokens:
            if name_low == tok:
                score += 20
            elif name_low.startswith(tok):
                score += 10
            elif tok in name_low:
                score += 6
            elif tok in path_low:
                score += 2
        if row["concept_id"] in top_concept_ids:
            score += 3
        if row["is_reflected"]:
            score += 1
        if row["kind"] in ("component", "system", "panel", "manager"):
            score += 2
        sym_scored.append(
            (
                score,
                {
                    "name": row["name"],
                    "kind": row["kind"],
                    "file": row["file_path"],
                    "line": row["line"],
                    "concept_id": row["concept_id"],
                    "reflected": bool(row["is_reflected"]),
                    "reflection_tag": row["reflection_tag"],
                    "bases": row["bases"],
                    "score": score,
                },
            )
        )

    sym_scored.sort(key=lambda x: (-x[0], x[1]["file"], x[1]["line"]))
    top_symbols = [item for _, item in sym_scored[:limit]]
    symbols_source = "direct"

    # If query matched domain concepts (e.g. Korean query) but no C++ symbol name matched directly,
    # surface key symbols from the #1 concept's entry files.
    if not top_symbols and top_concepts:
        lead = top_concepts[0]
        entry_files = lead.get("entry_files", [])
        if entry_files:
            placeholders = ",".join("?" for _ in entry_files)
            rows = conn.execute(
                f"""
                SELECT name, kind, file_path, line, concept_id, is_reflected, reflection_tag, bases
                FROM symbols
                WHERE kind != 'doc_heading' AND file_path IN ({placeholders})
                ORDER BY CASE kind
                    WHEN 'system' THEN 0 WHEN 'manager' THEN 1 WHEN 'panel' THEN 2
                    WHEN 'component' THEN 3 WHEN 'class' THEN 4 ELSE 5 END, file_path, line
                LIMIT ?
                """,
                [*entry_files, limit],
            ).fetchall()
            top_symbols = [
                {
                    "name": r["name"],
                    "kind": r["kind"],
                    "file": r["file_path"],
                    "line": r["line"],
                    "concept_id": r["concept_id"],
                    "reflected": bool(r["is_reflected"]),
                    "reflection_tag": r["reflection_tag"],
                    "bases": r["bases"],
                    "score": 0,
                }
                for r in rows
            ]
            if top_symbols:
                symbols_source = f"entry_files:{lead['id']}"

    # 3. Search docs (title + headings + path).
    doc_scored: list[tuple[int, dict[str, Any]]] = []
    headings_by_doc: dict[str, list[str]] = defaultdict(list)
    for row in conn.execute("SELECT name, file_path FROM symbols WHERE kind = 'doc_heading'").fetchall():
        headings_by_doc[row["file_path"]].append(row["name"])

    for row in conn.execute("SELECT path, title, concept_id FROM files WHERE kind = 'doc'").fetchall():
        if concept_filter and row["concept_id"] != concept_filter:
            continue
        title_low = row["title"].lower()
        path_low = row["path"].lower()
        headings = headings_by_doc.get(row["path"], [])
        headings_low = " ".join(headings).lower()
        score = 0
        matched_headings: list[str] = []
        for tok in match_tokens:
            if tok in title_low:
                score += 8
            if tok in path_low:
                score += 5
            if tok in headings_low:
                score += 4
                for h in headings:
                    if tok in h.lower() and h not in matched_headings:
                        matched_headings.append(h)
        if row["concept_id"] in top_concept_ids and score > 0:
            score += 3
        if score > 0:
            doc_scored.append(
                (
                    score,
                    {
                        "path": row["path"],
                        "title": row["title"],
                        "concept_id": row["concept_id"],
                        "matched_headings": matched_headings[:4],
                        "score": score,
                    },
                )
            )

    doc_scored.sort(key=lambda x: (-x[0], x[1]["path"]))
    top_docs = [item for _, item in doc_scored[: max(5, limit // 2)]]

    conn.close()
    return {
        "query": raw_query,
        "tokens": tokens,
        "concepts": top_concepts,
        "docs": top_docs,
        "symbols": top_symbols,
        "symbols_source": symbols_source,
    }


def run_concept(db_path: Path, concept_id: str) -> dict[str, Any]:
    conn = open_db(db_path)
    row = conn.execute("SELECT * FROM concepts WHERE id = ?", (concept_id,)).fetchone()
    if not row:
        available = [r["id"] for r in conn.execute("SELECT id FROM concepts ORDER BY id").fetchall()]
        conn.close()
        return {"found": False, "concept_id": concept_id, "available_concepts": available}

    rels: dict[str, list[str]] = defaultdict(list)
    for r in conn.execute("SELECT relation_type, target_id FROM concept_relations WHERE source_id = ?", (concept_id,)):
        rels[r["relation_type"]].append(r["target_id"])

    file_count = conn.execute("SELECT COUNT(*) FROM files WHERE concept_id = ?", (concept_id,)).fetchone()[0]
    key_symbols = [
        {
            "name": r["name"],
            "kind": r["kind"],
            "file": r["file_path"],
            "line": r["line"],
            "reflected": bool(r["is_reflected"]),
        }
        for r in conn.execute(
            """
            SELECT name, kind, file_path, line, is_reflected
            FROM symbols
            WHERE concept_id = ? AND kind IN ('component', 'system', 'panel', 'manager', 'interface')
            ORDER BY kind, name
            LIMIT 30
            """,
            (concept_id,),
        ).fetchall()
    ]
    conn.close()
    return {
        "found": True,
        "id": row["id"],
        "name": row["name"],
        "layer": row["layer"],
        "summary": row["summary"],
        "aliases": json.loads(row["aliases_json"]),
        "code_roots": json.loads(row["code_roots_json"]),
        "entry_files": json.loads(row["entry_files_json"]),
        "docs": json.loads(row["docs_json"]),
        "invariants": json.loads(row["invariants_json"]),
        "relations": dict(rels),
        "indexed_file_count": file_count,
        "key_symbols": key_symbols,
    }


def run_deps(db_path: Path, target: str, direction: str, limit: int) -> dict[str, Any]:
    conn = open_db(db_path)
    norm = target.replace("\\", "/")

    # Resolve target as file path, filename, or symbol name.
    file_matches = [
        r["path"]
        for r in conn.execute(
            "SELECT path FROM files WHERE path = ? OR path LIKE ? ORDER BY LENGTH(path) LIMIT 5",
            (norm, f"%/{norm}"),
        ).fetchall()
    ]
    sym_matches = conn.execute(
        "SELECT name, kind, file_path, line, bases FROM symbols WHERE LOWER(name) = LOWER(?) AND kind != 'doc_heading'",
        (target,),
    ).fetchall()

    resolved_files = list(dict.fromkeys(file_matches + [r["file_path"] for r in sym_matches]))
    if not resolved_files:
        conn.close()
        return {"found": False, "target": target}

    primary_file = resolved_files[0]
    outgoing: list[dict[str, str]] = []
    incoming: list[dict[str, str]] = []
    incoming_by_subsystem: dict[str, int] = defaultdict(int)

    if direction in ("both", "out"):
        for r in conn.execute(
            "SELECT include_target, resolved_path FROM file_includes WHERE src_path = ? ORDER BY include_target",
            (primary_file,),
        ).fetchall():
            outgoing.append({"include": r["include_target"], "resolved": r["resolved_path"]})

    if direction in ("both", "in"):
        basename = Path(primary_file).name
        rows = conn.execute(
            """
            SELECT DISTINCT i.src_path, f.subsystem, f.concept_id
            FROM file_includes i
            JOIN files f ON f.path = i.src_path
            WHERE i.resolved_path = ? OR (i.resolved_path = '' AND i.include_target = ?)
            ORDER BY i.src_path
            """,
            (primary_file, basename),
        ).fetchall()
        for r in rows:
            incoming_by_subsystem[r["subsystem"]] += 1
            if len(incoming) < limit:
                incoming.append({"file": r["src_path"], "subsystem": r["subsystem"], "concept_id": r["concept_id"]})

    # Inheritance edges if symbol matched (or symbols defined in primary_file).
    symbol_names = [r["name"] for r in sym_matches] or [
        r["name"]
        for r in conn.execute("SELECT name FROM symbols WHERE file_path = ? AND kind != 'doc_heading'", (primary_file,))
    ]
    bases: list[dict[str, str]] = []
    subclasses: list[dict[str, str]] = []
    for sname in symbol_names[:5]:
        for r in conn.execute("SELECT base_symbol FROM symbol_bases WHERE child_symbol = ?", (sname,)):
            bases.append({"symbol": sname, "base": r["base_symbol"]})
        for r in conn.execute(
            "SELECT child_symbol, child_file FROM symbol_bases WHERE base_symbol = ? LIMIT ?",
            (sname, limit),
        ):
            subclasses.append({"base": sname, "subclass": r["child_symbol"], "file": r["child_file"]})

    conn.close()
    return {
        "found": True,
        "target": target,
        "direction": direction,
        "primary_file": primary_file,
        "other_matches": resolved_files[1:],
        "outgoing_includes": outgoing[:limit],
        "outgoing_total": len(outgoing),
        "incoming_includes": incoming,
        "incoming_total": sum(incoming_by_subsystem.values()),
        "incoming_by_subsystem": dict(sorted(incoming_by_subsystem.items(), key=lambda x: (-x[1], x[0]))),
        "bases": bases,
        "subclasses": subclasses,
    }


def bfs_shortest_path(adj: dict[str, set[str]], start: str, goal: str) -> list[str] | None:
    if start == goal:
        return [start]
    queue: deque[list[str]] = deque([[start]])
    visited = {start}
    while queue:
        path = queue.popleft()
        cur = path[-1]
        for nxt in sorted(adj.get(cur, ())):
            if nxt == goal:
                return path + [nxt]
            if nxt not in visited:
                visited.add(nxt)
                queue.append(path + [nxt])
    return None


def run_path(db_path: Path, source: str, target: str) -> dict[str, Any]:
    conn = open_db(db_path)
    concepts = {r["id"] for r in conn.execute("SELECT id FROM concepts").fetchall()}

    if source in concepts and target in concepts:
        adj: dict[str, set[str]] = defaultdict(set)
        for r in conn.execute("SELECT source_id, relation_type, target_id FROM concept_relations").fetchall():
            if r["relation_type"] == "depends_on":
                adj[r["source_id"]].add(r["target_id"])
            elif r["relation_type"] == "used_by":
                adj[r["target_id"]].add(r["source_id"])

        directed = bfs_shortest_path(adj, source, target)
        undirected_adj: dict[str, set[str]] = defaultdict(set)
        for u, nbrs in adj.items():
            for v in nbrs:
                undirected_adj[u].add(v)
                undirected_adj[v].add(u)
        undirected = bfs_shortest_path(undirected_adj, source, target)

        # Also check actual code #include edges between concepts.
        code_adj: dict[str, set[str]] = defaultdict(set)
        for r in conn.execute(
            """
            SELECT DISTINCT f1.concept_id AS src_c, f2.concept_id AS dst_c
            FROM file_includes i
            JOIN files f1 ON f1.path = i.src_path
            JOIN files f2 ON f2.path = i.resolved_path
            WHERE f1.concept_id != '' AND f2.concept_id != '' AND f1.concept_id != f2.concept_id
            """
        ).fetchall():
            code_adj[r["src_c"]].add(r["dst_c"])
        code_path = bfs_shortest_path(code_adj, source, target)
        conn.close()
        return {
            "mode": "concept",
            "source": source,
            "target": target,
            "curated_directed_path": directed,
            "curated_undirected_path": undirected,
            "code_include_path": code_path,
        }

    # Fallback: file-level #include path.
    def _resolve_file(name: str) -> str | None:
        norm = name.replace("\\", "/")
        row = conn.execute(
            "SELECT path FROM files WHERE path = ? OR path LIKE ? ORDER BY LENGTH(path) LIMIT 1",
            (norm, f"%/{norm}"),
        ).fetchone()
        return row["path"] if row else None

    src_file = _resolve_file(source)
    dst_file = _resolve_file(target)
    if not src_file or not dst_file:
        conn.close()
        return {"mode": "unknown", "source": source, "target": target, "error": "Source or target not found as concept or file."}

    f_adj: dict[str, set[str]] = defaultdict(set)
    for r in conn.execute("SELECT src_path, resolved_path FROM file_includes WHERE resolved_path != ''").fetchall():
        f_adj[r["src_path"]].add(r["resolved_path"])
    fpath = bfs_shortest_path(f_adj, src_file, dst_file)
    conn.close()
    return {"mode": "file", "source": src_file, "target": dst_file, "include_path": fpath}


def run_stats(db_path: Path) -> dict[str, Any]:
    conn = open_db(db_path)
    meta = dict(conn.execute("SELECT key, value FROM meta").fetchall())
    by_layer = dict(conn.execute("SELECT layer, COUNT(*) FROM files GROUP BY layer ORDER BY COUNT(*) DESC").fetchall())
    by_sym_kind = dict(
        conn.execute("SELECT kind, COUNT(*) FROM symbols GROUP BY kind ORDER BY COUNT(*) DESC").fetchall()
    )
    concepts_count = conn.execute("SELECT COUNT(*) FROM concepts").fetchone()[0]
    reflected_count = conn.execute("SELECT COUNT(*) FROM symbols WHERE is_reflected = 1").fetchone()[0]
    inc_total = conn.execute("SELECT COUNT(*) FROM file_includes").fetchone()[0]
    inc_resolved = conn.execute("SELECT COUNT(*) FROM file_includes WHERE resolved_path != ''").fetchone()[0]
    unmapped_code = conn.execute(
        "SELECT COUNT(*) FROM files WHERE kind != 'doc' AND concept_id = ''"
    ).fetchone()[0]
    conn.close()
    return {
        "meta": meta,
        "db_size_kb": round(db_path.stat().st_size / 1024.0, 1),
        "concepts": concepts_count,
        "files_by_layer": by_layer,
        "symbols_by_kind": by_sym_kind,
        "reflected_symbols": reflected_count,
        "includes_total": inc_total,
        "includes_resolved": inc_resolved,
        "unmapped_code_files": unmapped_code,
    }


def print_query_text(res: dict[str, Any]) -> None:
    print(f"=== Query: {res['query']} ===")
    if res["concepts"]:
        print("\n[1] Matching Domain Concepts")
        for c in res["concepts"]:
            print(f"  * {c['id']} ({c['name']}) [layer: {c['layer']}, score: {c['score']}]")
            print(f"    {c['summary']}")
            if c["entry_files"]:
                print(f"    Entry: {', '.join(c['entry_files'][:5])}")
            if c["docs"]:
                print(f"    Docs : {', '.join(c['docs'][:4])}")
            rels = c.get("relations", {})
            if rels:
                rel_parts = [f"{k}=[{', '.join(v)}]" for k, v in rels.items() if v]
                if rel_parts:
                    print(f"    Rels : {' | '.join(rel_parts)}")
            for inv in c.get("invariants", [])[:2]:
                print(f"    Rule : {inv}")
    else:
        print("\n[1] Matching Domain Concepts: (none)")

    if res["docs"]:
        print("\n[2] Matching Docs")
        for d in res["docs"]:
            extra = f" | headings: {', '.join(d['matched_headings'])}" if d["matched_headings"] else ""
            print(f"  * {d['path']} — {d['title']}{extra}")

    if res["symbols"]:
        src = res.get("symbols_source", "direct")
        label = f" ({src})" if src != "direct" else ""
        print(f"\n[3] Matching Symbols{label}")
        for s in res["symbols"]:
            ref = f" [{s['reflection_tag']}]" if s["reflected"] else ""
            base = f" : {s['bases']}" if s["bases"] else ""
            cid = f" ({s['concept_id']})" if s["concept_id"] else ""
            print(f"  * {s['kind']:<9} {s['name']}{base}{ref} -> {s['file']}:{s['line']}{cid}")
    else:
        print("\n[3] Matching Symbols: (none)")


def print_deps_text(res: dict[str, Any]) -> None:
    if not res.get("found"):
        print(f"Not found: {res['target']}")
        return
    direction = res.get("direction", "both")
    print(f"=== Dependencies: {res['primary_file']} ===")
    if res["other_matches"]:
        print(f"Other matches: {', '.join(res['other_matches'])}")
    if direction in ("both", "out"):
        print(f"\nOutgoing #include ({res['outgoing_total']}):")
        for item in res["outgoing_includes"]:
            dest = item["resolved"] or "(external/unresolved)"
            print(f"  -> {item['include']}  [{dest}]")
    if direction in ("both", "in"):
        print(f"\nIncoming #include ({res['incoming_total']}):")
        if res["incoming_by_subsystem"]:
            summary = ", ".join(f"{k}:{v}" for k, v in list(res["incoming_by_subsystem"].items())[:8])
            print(f"  Subsystems: {summary}")
        for item in res["incoming_includes"]:
            print(f"  <- {item['file']} ({item['subsystem']})")
    if res["bases"]:
        print("\nInherits From:")
        for b in res["bases"]:
            print(f"  {b['symbol']} -> {b['base']}")
    if res["subclasses"]:
        print("\nKnown Subclasses:")
        for s in res["subclasses"]:
            print(f"  {s['subclass']} ({s['file']}) -> {s['base']}")


def main(argv: list[str] | None = None) -> int:
    configure_stdio()
    parser = argparse.ArgumentParser(description="BamEngine 2-Layer Ontology & SQLite Code Index CLI")
    parser.add_argument("--root", type=Path, default=default_repo_root(), help="Repository root directory")
    parser.add_argument("--ontology", type=Path, default=None, help="Path to domain_ontology.json")
    parser.add_argument("--db", type=Path, default=None, help="Path to SQLite index database")
    parser.add_argument("--no-auto-update", action="store_true", help="Skip lazy incremental refresh before queries")
    parser.add_argument("--json", action="store_true", help="Emit machine-readable JSON output")

    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("validate", help="Validate domain_ontology.json paths and references (read-only)")
    sub.add_parser("build", help="Rebuild full SQLite code structure index")
    sub.add_parser("update", help="Incrementally update SQLite index for changed files")

    p_query = sub.add_parser("query", help="Search concepts, docs, and symbols by keyword")
    p_query.add_argument("terms", nargs="+", help="Search keywords (Korean or English)")
    p_query.add_argument("--limit", type=int, default=12, help="Max symbols to return")
    p_query.add_argument("--layer", type=str, default=None, help="Filter by layer (engine/editor/client/plugins/independent)")
    p_query.add_argument("--concept", type=str, default=None, help="Filter by concept id")

    p_concept = sub.add_parser("concept", help="Inspect a single domain concept in detail")
    p_concept.add_argument("concept_id", help="Concept ID from domain_ontology.json")

    p_deps = sub.add_parser("deps", help="Show incoming/outgoing #include and inheritance dependencies")
    p_deps.add_argument("target", help="File path, filename (e.g. Renderer.h), or symbol name")
    p_deps.add_argument("--direction", choices=("both", "in", "out"), default="both")
    p_deps.add_argument("--limit", type=int, default=20)

    p_path = sub.add_parser("path", help="Find shortest dependency path between two concepts or files")
    p_path.add_argument("source", help="Source concept id or file")
    p_path.add_argument("target", help="Target concept id or file")

    sub.add_parser("stats", help="Show index statistics")

    args = parser.parse_args(argv)
    repo_root = args.root.resolve()
    ontology_path = (args.ontology or (repo_root / "Docs" / "Ontology" / "domain_ontology.json")).resolve()
    db_path = (args.db or (repo_root / ".bam" / "ontology.db")).resolve()

    if args.command == "validate":
        res = validate_ontology(repo_root, ontology_path)
        if args.json:
            print(json.dumps(res, indent=2, ensure_ascii=False))
        else:
            status = "PASS" if res["ok"] else "FAIL"
            print(f"[{status}] Concepts: {res.get('concept_count', 0)}, Layers: {res.get('layer_count', 0)}")
            for err in res["errors"]:
                print(f"  ERROR: {err}")
            for warn in res["warnings"]:
                print(f"  WARN : {warn}")
        return 0 if res["ok"] else 1

    if args.command in ("build", "update"):
        res = build_or_update(repo_root, ontology_path, db_path, incremental=(args.command == "update"))
        if args.json:
            print(json.dumps(res, indent=2, ensure_ascii=False))
        else:
            print(
                f"[{res['mode'].upper()}] {res['elapsed_sec']}s | files={res['total_files']} "
                f"(parsed={res['parsed_files']}, skipped={res['skipped_files']}, deleted={res['deleted_files']}) | "
                f"symbols={res['total_symbols']} | includes={res['resolved_includes']}/{res['total_includes']} | "
                f"db={res['db_path']}"
            )
        return 0

    try:
        ensure_fresh_index(repo_root, ontology_path, db_path, auto_update=(not args.no_auto_update))

        if args.command == "query":
            res = run_query(db_path, " ".join(args.terms), args.limit, args.layer, args.concept)
            if args.json:
                print(json.dumps(res, indent=2, ensure_ascii=False))
            else:
                print_query_text(res)
            return 0

        if args.command == "concept":
            res = run_concept(db_path, args.concept_id)
            if args.json:
                print(json.dumps(res, indent=2, ensure_ascii=False))
            else:
                if not res["found"]:
                    print(f"Concept not found: {args.concept_id}")
                    print("Available:", ", ".join(res["available_concepts"]))
                    return 1
                print(f"=== {res['id']} — {res['name']} [{res['layer']}] ===")
                print(res["summary"])
                print(f"Indexed files: {res['indexed_file_count']}")
                print("Code roots :", ", ".join(res["code_roots"]))
                print("Entry files:", ", ".join(res["entry_files"]))
                print("Docs       :", ", ".join(res["docs"]))
                for inv in res["invariants"]:
                    print(f"Rule       : {inv}")
                if res["key_symbols"]:
                    print("Key symbols:")
                    for s in res["key_symbols"]:
                        ref = " [reflected]" if s["reflected"] else ""
                        print(f"  * {s['kind']:<9} {s['name']}{ref} -> {s['file']}:{s['line']}")
            return 0

        if args.command == "deps":
            res = run_deps(db_path, args.target, args.direction, args.limit)
            if args.json:
                print(json.dumps(res, indent=2, ensure_ascii=False))
            else:
                print_deps_text(res)
            return 0 if res.get("found") else 1

        if args.command == "path":
            res = run_path(db_path, args.source, args.target)
            if args.json:
                print(json.dumps(res, indent=2, ensure_ascii=False))
            else:
                print(json.dumps(res, indent=2, ensure_ascii=False))
            return 0

        if args.command == "stats":
            res = run_stats(db_path)
            if args.json:
                print(json.dumps(res, indent=2, ensure_ascii=False))
            else:
                print(f"=== BamEngine Ontology Index ({res['db_size_kb']} KB) ===")
                print(f"Built at : {res['meta'].get('built_at', 'unknown')}")
                print(f"Concepts : {res['concepts']} | Reflected symbols: {res['reflected_symbols']}")
                print(f"Includes : {res['includes_resolved']}/{res['includes_total']} resolved")
                print(f"Unmapped code files: {res['unmapped_code_files']}")
                print("Files by layer :", res["files_by_layer"])
                print("Symbols by kind:", res["symbols_by_kind"])
            return 0
    except FileNotFoundError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
