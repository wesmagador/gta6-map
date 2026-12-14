#!/usr/bin/env python3
"""
Baixa todos os marcadores e traduções PT-BR de https://jeanropke.github.io/GTAVIMap/
e gera o banco binário compacto dist/ViceMapData.bin para o mod ViceMap.asi.
"""

import json
import os
import pathlib
import re
import struct
import sys
import time
import urllib.error
import urllib.request

BASE_URL = "https://jeanropke.github.io/GTAVIMap/"
MAGIC = b"VMAP"
FORMAT_VERSION = 1

# Seções exatas na ordem da barra lateral do GTAVIMap (imagem de referência)
SECTIONS = [
    ("locations", "LOCAIS", 0x38BDF8, [
        ("points_of_interest", "PONTOS DE INTERESSE", 0x38BDF8, 0x1857A152, 0x9D9CBBA2),
        ("vehicles",           "TRANSPORTE E SERVIÇOS", 0x60A5FA, 0x138641C4, 0x79B23F08),
        ("locations",          "LOJAS", 0xA78BFA, 0xFF09764C, 0x84B5D2CC),
        ("style",              "ESTILO", 0xF472B6, 0xFF09764C, 0x4979802D),
        ("food_drink",         "COMIDAS E BEBIDAS", 0xFB923C, 0xFF09764C, 0xDA590E4C),
    ]),
    ("robberies", "ROUBOS", 0xF87171, [
        ("robberies",          "ALVOS", 0xF87171, 0x318C617C, 0xCA2653D0),
        ("illegal_operations", "OPERAÇÕES ILEGAIS", 0xEF4444, 0x318C617C, 0xA55522DB),
        ("goods_dropoffs",     "LOCAIS DE ENTREGA - MERCADORIAS", 0xFB7185, 0x1857A152, 0x84B5D2CC),
        ("vehicle_dropoffs",   "LOCAIS DE ENTREGA - VEÍCULOS", 0xFDA4AF, 0x138641C4, 0x682549AA),
    ]),
    ("collections", "COLEÇÕES", 0xFACC15, [
        ("waink_locations",    "LOCAIS WAINK", 0xFDE047, 0xDE4F6F5C, 0x6B01EA3B),
        ("exploration",        "EXPLORAÇÃO", 0xFACC15, 0xDE4F6F5C, 0x297869FB),
        ("collectible_cards",  "CARTAS COLECIONÁVEIS", 0xFBBF24, 0xDE4F6F5C, 0x297869FB),
        ("collectables",       "COLECIONÁVEIS", 0xEAB308, 0xDE4F6F5C, 0x297869FB),
    ]),
    ("activities", "ATIVIDADES", 0x4ADE80, [
        ("missions",           "MISSÕES", 0xFBBF24, 0x63B83205, 0xDDFBA6AB),
        ("sports",             "ESPORTES", 0x4ADE80, 0xC277C3A0, 0xC277C3A0),
        ("activities",         "ATIVIDADES SECUNDÁRIAS", 0x34D399, 0xC277C3A0, 0xC277C3A0),
        ("stunts",             "ACROBACIAS", 0x2DD4BF, 0xC277C3A0, 0x4BBD2DE0),
        ("racing",             "CORRIDAS", 0x22D3EE, 0xC277C3A0, 0x682549AA),
        ("random_encounters",  "ENCONTROS ALEATÓRIOS", 0xA3E635, 0xEC972124, 0x9D9CBBA2),
    ]),
    ("easter_eggs", "EASTER EGGS", 0xE879F9, [
        ("easter_eggs",        "EASTER EGGS", 0xE879F9, 0x9A7FB0BF, 0x297869FB),
    ]),
    ("vehicles_cat", "VEÍCULOS", 0x60A5FA, []),
]

# BLIP_STYLE_* e BLIP_* verificados em blip_data.zmt do GTA VI
BLIP_STYLE_COLLECTIBLE = 0xDE4F6F5C
BLIP_STYLE_STORE       = 0xFF09764C
BLIP_STYLE_ACTIVITY    = 0xC277C3A0
BLIP_STYLE_MISSION     = 0x63B83205
BLIP_STYLE_ENEMY       = 0x318C617C
BLIP_STYLE_GARAGE      = 0x138641C4
BLIP_STYLE_OBJECTIVE   = 0x1857A152
BLIP_STYLE_PICKUP      = 0xEC972124
BLIP_STYLE_FRIENDLY    = 0xFAAB68A9
BLIP_STYLE_DEBUG_PINK  = 0x9A7FB0BF
BLIP_STYLE_DEBUG_BLUE  = 0x29BD62ED

ICON_TO_STYLE_SPRITE = [
    ("stunt_jump",    BLIP_STYLE_ACTIVITY,    0x4BBD2DE0),
    ("base_jump",     BLIP_STYLE_ACTIVITY,    0x6588E01A),
    ("parachute",     BLIP_STYLE_ACTIVITY,    0x43353601),
    ("racing",        BLIP_STYLE_ACTIVITY,    0x682549AA),
    ("race",          BLIP_STYLE_ACTIVITY,    0x682549AA),
    ("card",          BLIP_STYLE_COLLECTIBLE, 0x297869FB),
    ("collect",       BLIP_STYLE_COLLECTIBLE, 0x297869FB),
    ("easter_egg",    BLIP_STYLE_DEBUG_PINK,  0x297869FB),
    ("watch",         BLIP_STYLE_COLLECTIBLE, 0x4979802D),
    ("atm",           BLIP_STYLE_STORE,       0xB3A91E6D),
    ("bank",          BLIP_STYLE_ENEMY,       0x84B5D2CC),
    ("jewelry",       BLIP_STYLE_ENEMY,       0x84B5D2CC),
    ("pawn",          BLIP_STYLE_STORE,       0x84B5D2CC),
    ("safe",          BLIP_STYLE_ENEMY,       0xCA2653D0),
    ("ammu",          BLIP_STYLE_STORE,       0xA55522DB),
    ("gun",           BLIP_STYLE_STORE,       0xA55522DB),
    ("weapon",        BLIP_STYLE_PICKUP,      0xA55522DB),
    ("bar",           BLIP_STYLE_STORE,       0xDA590E4C),
    ("club",          BLIP_STYLE_STORE,       0xDA590E4C),
    ("garage",        BLIP_STYLE_GARAGE,      0x79B23F08),
    ("boat",          BLIP_STYLE_GARAGE,      0x525CC367),
    ("plane",         BLIP_STYLE_GARAGE,      0x41A03275),
    ("heli",          BLIP_STYLE_GARAGE,      0xF41EFBB0),
    ("vehicle",       BLIP_STYLE_DEBUG_BLUE,  0x682549AA),
    ("car",           BLIP_STYLE_DEBUG_BLUE,  0x682549AA),
    ("photo",         BLIP_STYLE_COLLECTIBLE, 0x6B01EA3B),
    ("waink",         BLIP_STYLE_COLLECTIBLE, 0x6B01EA3B),
    ("keypad",        BLIP_STYLE_OBJECTIVE,   0x13184D2B),
    ("mission",       BLIP_STYLE_MISSION,     0xDDFBA6AB),
]


def fetch_text(rel_path: str, retries: int = 5) -> str:
    url = BASE_URL + rel_path
    last_err = None
    for attempt in range(retries):
        try:
            req = urllib.request.Request(
                url,
                headers={"User-Agent": "Mozilla/5.0 (ViceMap Data Builder)"},
            )
            with urllib.request.urlopen(req, timeout=20) as resp:
                return resp.read().decode("utf-8", "ignore")
        except Exception as exc:
            last_err = exc
            time.sleep(0.8 * (attempt + 1))
    raise RuntimeError(f"Falha ao baixar {url}: {last_err}")


def fetch_json(rel_path: str):
    return json.loads(fetch_text(rel_path))


def humanize_key(key: str) -> str:
    s = re.sub(r"^(base\.|native_|ui\.menu\.)", "", key)
    s = re.sub(r"\.(name|desc)$", "", s)
    s = s.replace("_", " ").strip()
    return s.title() if s else key


def resolve_i18n(key: str, pt: dict, en: dict) -> str:
    if not key:
        return ""
    for candidate in (f"base.{key}.name", key, f"{key}.name"):
        val = pt.get(candidate) or en.get(candidate)
        if isinstance(val, str) and val.strip():
            return val.strip()
    return ""


def resolve_group_name(group_key: str, pt: dict, en: dict, default_label: str = "") -> str:
    alias = {
        "robberies": "ui.menu.robbery_targets",
        "locations": "ui.menu.shops",
        "vehicles": "ui.menu.vehicle_locations",
        "activities": "ui.menu.side_activities",
    }.get(group_key)
    if alias:
        v = pt.get(alias) or en.get(alias)
        if isinstance(v, str) and v.strip():
            return v.strip().upper()
    v = pt.get(f"base.{group_key}.name") or en.get(f"base.{group_key}.name")
    if isinstance(v, str) and v.strip():
        return v.strip().upper()
    if default_label:
        return default_label.upper()
    return humanize_key(group_key).upper()


def pick_blip_appearance(icon_name: str, group_style: int, group_sprite: int):
    low = (icon_name or "").lower()
    for needle, style_h, sprite_h in ICON_TO_STYLE_SPRITE:
        if needle in low:
            return style_h, sprite_h
    return group_style, group_sprite


def is_generic_marker_key(mkey: str) -> bool:
    return bool(
        re.match(r"^(native_script_|native_vehicle_|native_card_|native_prop_|point_|loc_)", mkey)
        or re.fullmatch(r"[0-9a-fA-F_]{6,}", mkey)
    )


def main():
    script_dir = pathlib.Path(__file__).resolve().parent
    repo_root = script_dir.parent
    dist_dir = repo_root / "dist"
    dist_dir.mkdir(parents=True, exist_ok=True)
    out_bin = dist_dir / "ViceMapData.bin"

    print("[ViceMap] Baixando traduções e lista de datasets de GTAVIMap...")
    pt = fetch_json("locales/pt.json")
    en = fetch_json("locales/en.json")
    datasets_doc = fetch_json("data/datasets.json")
    datasets = datasets_doc.get("datasets", [])
    print(f"[ViceMap] {len(datasets)} datasets encontrados, {len(pt)} chaves PT-BR.")

    # Mapear grupos conhecidos -> seção
    group_info = {}  # group_key -> dict(section_key, label, color, style, sprite)
    ordered_groups = []
    for sec_key, sec_label, sec_color, grp_list in SECTIONS:
        for gkey, glabel, gcolor, gstyle, gsprite in grp_list:
            resolved = resolve_group_name(gkey, pt, en, glabel)
            group_info[gkey] = {
                "section_key": sec_key,
                "label": resolved,
                "color": gcolor,
                "style": gstyle,
                "sprite": gsprite,
            }
            ordered_groups.append(gkey)

    # Coletar categorias e marcadores de todos os datasets
    categories_map = {}  # (group_key, cat_key) -> dict
    failed = []
    for idx, ds in enumerate(datasets, 1):
        ds_id = ds.get("id", "?")
        ds_path = ds.get("path", "")
        if not ds_path:
            continue
        try:
            doc = fetch_json(ds_path)
        except Exception as exc:
            print(f"[ERRO] ({idx}/{len(datasets)}) {ds_id}: {exc}")
            failed.append(ds_id)
            continue

        if not isinstance(doc, list):
            continue

        for entry in doc:
            if not isinstance(entry, dict):
                continue
            gkey = (entry.get("group") or "other").strip()
            ckey = (entry.get("key") or gkey).strip()
            icon = (entry.get("icon") or "").strip()
            raw_markers = entry.get("markers", [])
            if not isinstance(raw_markers, list) or not raw_markers:
                if "x" in entry and "y" in entry:
                    raw_markers = [entry]
                else:
                    continue

            # Registrar grupo dinâmico (ex: native_vehicle_*)
            if gkey not in group_info:
                if gkey.startswith("native_vehicle_"):
                    sec_key = "vehicles_cat"
                    gcolor = 0x60A5FA
                    gstyle = BLIP_STYLE_DEBUG_BLUE
                    if "boat" in gkey:
                        gsprite = 0x525CC367
                    elif "plane" in gkey:
                        gsprite = 0x41A03275
                    elif "heli" in gkey:
                        gsprite = 0xF41EFBB0
                    else:
                        gsprite = 0x682549AA
                else:
                    sec_key = "other"
                    gcolor = 0x94A3B8
                    gstyle = BLIP_STYLE_OBJECTIVE
                    gsprite = 0x9D9CBBA2
                group_info[gkey] = {
                    "section_key": sec_key,
                    "label": resolve_group_name(gkey, pt, en),
                    "color": gcolor,
                    "style": gstyle,
                    "sprite": gsprite,
                }
                ordered_groups.append(gkey)

            gmeta = group_info[gkey]
            style_h, sprite_h = pick_blip_appearance(icon, gmeta["style"], gmeta["sprite"])

            cat_id = (gkey, ckey)
            if cat_id not in categories_map:
                cname = resolve_i18n(ckey, pt, en) or resolve_i18n(icon, pt, en) or humanize_key(ckey)
                categories_map[cat_id] = {
                    "group_key": gkey,
                    "cat_key": ckey,
                    "name": cname,
                    "style": style_h,
                    "sprite": sprite_h,
                    "color": gmeta["color"],
                    "markers": [],
                }

            cat_obj = categories_map[cat_id]
            for m_idx, m in enumerate(raw_markers, 1):
                if not isinstance(m, dict):
                    continue
                if "x" not in m or "y" not in m:
                    continue
                try:
                    mx = float(m["x"])
                    my = float(m["y"])
                    mz = float(m.get("z", 0.0))
                except (TypeError, ValueError):
                    continue

                mkey = (m.get("key") or "").strip()
                mtitle = (m.get("title") or "").strip()
                mname = ""
                if mtitle:
                    mname = mtitle
                elif mkey:
                    mname = resolve_i18n(mkey, pt, en)
                    if not mname and not is_generic_marker_key(mkey):
                        mname = humanize_key(mkey)
                if not mname:
                    mname = f"{cat_obj['name']} #{m_idx}" if len(raw_markers) > 1 else cat_obj["name"]

                cat_obj["markers"].append((mx, my, mz, mname))

        if idx % 10 == 0 or idx == len(datasets):
            print(f"[ViceMap] Processado {idx}/{len(datasets)} datasets...")

    if failed:
        print(f"[AVISO] Datasets que falharam: {failed}", file=sys.stderr)
        if len(failed) > 2:
            sys.exit(2)

    # Garantir seção "other" se algum grupo caiu fora das 6 principais
    sec_defs = list(SECTIONS)
    if any(info["section_key"] == "other" for info in group_info.values()):
        sec_defs.append(("other", "OUTROS", 0x94A3B8, []))

    # Filtrar apenas seções, grupos e categorias que têm marcadores reais
    cats_by_group = {}
    for (_, _), cat_obj in categories_map.items():
        if cat_obj["markers"]:
            cats_by_group.setdefault(cat_obj["group_key"], []).append(cat_obj)

    for gk in cats_by_group:
        cats_by_group[gk].sort(key=lambda c: (-len(c["markers"]), c["name"].lower()))

    groups_by_section = {}
    for gk in ordered_groups:
        if gk in cats_by_group:
            sk = group_info[gk]["section_key"]
            groups_by_section.setdefault(sk, []).append(gk)

    # Ordenar grupos de veículos por quantidade decrescente
    if "vehicles_cat" in groups_by_section:
        groups_by_section["vehicles_cat"].sort(
            key=lambda gk: -sum(len(c["markers"]) for c in cats_by_group[gk])
        )

    # Montar tabelas finais + tabela de strings UTF-8
    str_pool = bytearray()
    str_cache = {}

    def add_str(s: str) -> int:
        if s in str_cache:
            return str_cache[s]
        off = len(str_pool)
        str_pool.extend(s.encode("utf-8", "replace"))
        str_pool.append(0)
        str_cache[s] = off
        return off

    sec_records = []
    grp_records = []
    cat_records = []
    mkr_records = []

    for sec_key, sec_label, sec_color, _ in sec_defs:
        gkeys = groups_by_section.get(sec_key, [])
        if not gkeys:
            continue
        grp_start = len(grp_records)
        for gk in gkeys:
            gmeta = group_info[gk]
            cats = cats_by_group[gk]
            cat_start = len(cat_records)
            for cat_obj in cats:
                mkr_start = len(mkr_records)
                for mx, my, mz, mname in cat_obj["markers"]:
                    mkr_records.append((
                        mx, my, mz,
                        add_str(mname),
                        len(cat_records),
                    ))
                mkr_count = len(mkr_records) - mkr_start
                cat_records.append((
                    add_str(cat_obj["cat_key"]),
                    add_str(cat_obj["name"]),
                    len(grp_records),
                    mkr_start,
                    mkr_count,
                    cat_obj["style"],
                    cat_obj["sprite"],
                    cat_obj["color"],
                ))
            cat_count = len(cat_records) - cat_start
            grp_records.append((
                add_str(gk),
                add_str(gmeta["label"]),
                len(sec_records),
                cat_start,
                cat_count,
                gmeta["color"],
            ))
        grp_count = len(grp_records) - grp_start
        sec_records.append((
            add_str(sec_key),
            add_str(sec_label),
            grp_start,
            grp_count,
            sec_color,
        ))

    # Gravar binário Little-Endian
    # Header: 4s magic, 6x uint32 (version, secCount, grpCount, catCount, mkrCount, strBytes) = 28 bytes
    # SectionRec: 5x uint32 (keyOff, nameOff, grpStart, grpCount, colorRgb) = 20 bytes
    # GroupRec:   6x uint32 (keyOff, nameOff, secIdx, catStart, catCount, colorRgb) = 24 bytes
    # CategoryRec:8x uint32 (keyOff, nameOff, grpIdx, mkrStart, mkrCount, styleHash, spriteHash, colorRgb) = 32 bytes
    # MarkerRec:  3f + 2x uint32 (x, y, z, nameOff, catIdx) = 20 bytes
    with open(out_bin, "wb") as f:
        f.write(struct.pack(
            "<4s6I",
            MAGIC,
            FORMAT_VERSION,
            len(sec_records),
            len(grp_records),
            len(cat_records),
            len(mkr_records),
            len(str_pool),
        ))
        for rec in sec_records:
            f.write(struct.pack("<5I", *rec))
        for rec in grp_records:
            f.write(struct.pack("<6I", *rec))
        for rec in cat_records:
            f.write(struct.pack("<8I", *rec))
        for rec in mkr_records:
            f.write(struct.pack("<3f2I", *rec))
        f.write(str_pool)

    size_kb = out_bin.stat().st_size / 1024.0
    print(
        f"[ViceMap] Gerado {out_bin} ({size_kb:.1f} KB): "
        f"{len(sec_records)} secoes, {len(grp_records)} grupos, "
        f"{len(cat_records)} categorias, {len(mkr_records)} marcadores."
    )


if __name__ == "__main__":
    main()
