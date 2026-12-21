#!/usr/bin/env python3
"""Focused HERO CLI regression; one real FFDec export/import when invoked."""
from __future__ import annotations

import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import uuid
import xml.etree.ElementTree as ET

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import _common as common  # noqa: E402

PUBLIC = common.PUBLIC
PACKAGING = common.PACKAGING
OUT = common.OUT
CLI = PACKAGING / "movies" / "hero_movie.py"
LIFECYCLE_FIXTURE = Path(__file__).with_name("hero_editor_lifecycle_fixture.js")

from movies import hero_movie as producer  # noqa: E402
from ui.codec import gfx_codec, toolchain  # noqa: E402
from ui.hero import hero_level_skin, hero_movie_splice  # noqa: E402


def invoke(
    donor: Path, level_donor: Path, roster: Path, ffdec: Path, jdk: Path, output: Path
) -> subprocess.CompletedProcess:
    return common.run_subprocess(
        [
            sys.executable, "-B", str(CLI), "--donor", str(donor),
            "--level-donor", str(level_donor), "--roster", str(roster),
            "--ffdec-dir", str(ffdec), "--jdk-dir", str(jdk),
            "--output-dir", str(output),
        ],
        timeout=720,
    )


def splice_checks(
    donor: bytes, compiled: bytes, template: bytes, roster_bytes: bytes, exported_source: bytes
) -> None:
    """Exercise shared AS source generation and reversible AVM1 bytecode splicing in memory."""
    expected_source = hero_movie_splice.source(roster_bytes, "HERO")
    common.require(exported_source == expected_source, "generated hero AS source mismatch")

    rebuilt, structure = hero_movie_splice.derive_movie(
        donor, (producer.DONOR_BYTES, producer.DONOR_SHA256), compiled, "HERO",
        has_portrait_routes=False,
    )
    common.require(
        structure["native_movie_exactly_recoverable"] is True
        and structure["native_presentation_tails"] == [
            "Receive_PopulateHeroInfo", "Receive_ShowPrestigeButton", "Receive_CanAccessHero"]
        and structure["shared_level_style"] == ["LssAiStyleLevelButton", "LssAiStyleLevelDropdown"],
        "splice structure",
    )
    common.require(len(rebuilt) > len(donor), "spliced movie grew")

    common.expect_toolchain_refusal(
        lambda: hero_movie_splice.derive_movie(
            donor + b"x", (producer.DONOR_BYTES, producer.DONOR_SHA256), compiled, "HERO",
            has_portrait_routes=False),
        "HERO_DONOR_IDENTITY",
    )
    common.expect_toolchain_refusal(
        lambda: hero_movie_splice.derive_movie(
            donor, (producer.DONOR_BYTES, producer.DONOR_SHA256), template, "HERO",
            has_portrait_routes=False),
        "HERO_PROJECT_FUNCTIONS",
    )


def lifecycle_fixture_checks(roster: Path) -> None:
    node = shutil.which("node")
    common.require(node is not None, "Node.js is required for the hero editor lifecycle fixture")
    assert node is not None
    result = common.run_subprocess([node, str(LIFECYCLE_FIXTURE), str(roster)], timeout=30)
    common.require(result.returncode == 0, f"hero owner lifecycle fixture: {result.stdout} {result.stderr}")


def closure_refusals(level_donor: bytes, source_xml: bytes) -> None:
    original_pin = hero_level_skin.DONOR_PIN
    try:
        movie = gfx_codec.Movie(level_donor)
        target = next(tag for tag in movie.tags if tag.code == 39 and tag.len >= 2
                      and struct.unpack_from("<H", level_donor, tag.body)[0] == 1036)
        altered = bytearray(level_donor)
        altered[target.body + 5] ^= 1
        hero_level_skin.DONOR_PIN = (len(altered), toolchain.sha(altered))
        common.expect_toolchain_refusal(lambda: hero_level_skin._checked_donor(bytes(altered)),
                                        "HERO_LEVEL_DONOR_COMPONENT_MISMATCH")
        clone = next(tag for tag in movie.tags if tag.code == 39 and tag.len >= 2
                     and struct.unpack_from("<H", level_donor, tag.body)[0] == 1082)
        altered = bytearray(level_donor)
        altered[clone.body + 7] ^= 1
        hero_level_skin.DONOR_PIN = (len(altered), toolchain.sha(altered))
        common.expect_toolchain_refusal(lambda: hero_level_skin._checked_donor(bytes(altered)),
                                        "HERO_LEVEL_DONOR_COMPONENT_MISMATCH")
        hero_level_skin.DONOR_PIN = original_pin
        common.expect_toolchain_refusal(
            lambda: hero_level_skin._xml_selection(source_xml, movie, {hero_level_skin.FIRST_PRIVATE_ID}),
            "HERO_LEVEL_CHARACTER_COLLISION",
        )
    finally:
        hero_level_skin.DONOR_PIN = original_pin


def native_thumb_action_refusals(level_donor: bytes, source_xml: bytes) -> None:
    """Exercise the six required Stop frames without accepting other code."""
    movie = gfx_codec.Movie(level_donor)

    def altered(change) -> bytes:
        root = ET.fromstring(source_xml)
        tags = root.find("tags")
        common.require(tags is not None, "source XML tag list")
        assert tags is not None
        change(tags)
        return ET.tostring(root, encoding="utf-8", xml_declaration=True)

    def sprite(tags, ident):
        matches = [tag for tag in tags if tag.get("type") == "DefineSpriteTag"
                   and tag.get("spriteId") == str(ident)]
        common.require(len(matches) == 1, "unique thumb sprite")
        return matches[0]

    def change_stop(tags):
        child = sprite(tags, 1064).find("subTags")[0]
        child.set("actionBytes", "0600")

    def extra_action(tags):
        ET.SubElement(sprite(tags, 1082).find("subTags"), "item",
                      {"type": "DoActionTag", "actionBytes": "0700", "forceWriteAsLong": "true"})

    def init_action(tags):
        ET.SubElement(sprite(tags, 1082).find("subTags"), "item",
                      {"type": "DoInitActionTag", "actionBytes": "0700"})

    def clip_action(tags):
        sprite(tags, 1073).find("subTags")[0].set("placeFlagHasClipActions", "true")

    def change_frame(tags):
        sprite(tags, 1068).find("subTags")[1].set("name", "other")

    def missing_thumb(tags):
        sprite(tags, 1073).find("subTags")[2].set("characterId", "1064")

    def foreign_font(tags):
        imports = [tag for tag in tags if tag.get("type") == "ImportAssets2Tag"
                   and any(item.text == "1024" for item in tag.find("tags"))]
        common.require(len(imports) == 1, "unique thumb font")
        imports[0].set("url", "../foreign-font.swf")

    def button(tags, ident):
        matches = [tag for tag in tags if tag.get("type") == "DefineButton2Tag"
                   and tag.get("buttonId") == str(ident)]
        common.require(len(matches) == 1, "unique scroll button")
        return matches[0]

    def conditional_button_action(tags):
        ET.SubElement(button(tags, 1058).find("actions"), "item", {"type": "BUTTONCONDACTION"})

    def button_state(tags):
        button(tags, 1058).find("characters")[0].set("buttonStateUp", "false")

    def unsupported_button(tags):
        records = sprite(tags, 1078).find("subTags")
        down = next(item for item in records if item.get("name") == "btn_down")
        down.set("characterId", "277")

    def shape_bitmap(tags):
        shapes = [tag for tag in tags if tag.get("type") == "DefineShapeTag" and tag.get("shapeId") == "623"]
        common.require(len(shapes) == 1, "unique level arrow shape")
        fill = next(item for item in shapes[0].iter() if item.get("type") == "FILLSTYLE"
                    and item.get("bitmapId") == "32")
        fill.set("bitmapId", "33")

    for mutate in (change_stop, extra_action, init_action, clip_action, change_frame):
        common.expect_toolchain_refusal(
            lambda m=mutate: hero_level_skin._xml_selection(altered(m), movie, set()),
            "HERO_LEVEL_ACTION_IN_ASSET_REFUSED",
        )
    common.expect_toolchain_refusal(lambda: hero_level_skin._xml_selection(altered(missing_thumb), movie, set()),
                                    "HERO_LEVEL_REQUIRED_THUMB_MISSING")
    common.expect_toolchain_refusal(lambda: hero_level_skin._xml_selection(altered(foreign_font), movie, set()),
                                    "HERO_LEVEL_IMPORT_SOURCE")
    common.expect_toolchain_refusal(
        lambda: hero_level_skin._xml_selection(altered(conditional_button_action), movie, set()),
        "HERO_LEVEL_BUTTON_ACTION_REFUSED",
    )
    common.expect_toolchain_refusal(lambda: hero_level_skin._xml_selection(altered(button_state), movie, set()),
                                    "HERO_LEVEL_BUTTON_STATE_REFUSED")
    common.expect_toolchain_refusal(lambda: hero_level_skin._xml_selection(altered(unsupported_button), movie, set()),
                                    "HERO_LEVEL_BUTTON_ID_REFUSED")
    common.expect_toolchain_refusal(lambda: hero_level_skin._xml_selection(altered(shape_bitmap), movie, set()),
                                    "HERO_LEVEL_SHAPE_BITMAP_INVENTORY")

    sprite_tag = next(tag for tag in movie.tags if tag.code == 39 and tag.len >= 2
                      and struct.unpack_from("<H", level_donor, tag.body)[0] == 1064)
    action = next(tag for tag in gfx_codec.sprite_children(level_donor, sprite_tag) if tag.code == 12)
    corrupted = bytearray(level_donor)
    corrupted[action.body] = 0x06
    common.expect_toolchain_refusal(
        lambda: hero_level_skin._xml_selection(source_xml, gfx_codec.Movie(bytes(corrupted)), set()),
        "HERO_LEVEL_ACTION_IN_ASSET_REFUSED",
    )
    button_tag = next(tag for tag in movie.tags if tag.code == 34 and tag.len >= 2
                      and struct.unpack_from("<H", level_donor, tag.body)[0] == 1058)
    corrupted = bytearray(level_donor)
    corrupted[button_tag.body + 5] ^= 1
    common.expect_toolchain_refusal(
        lambda: hero_level_skin._xml_selection(source_xml, gfx_codec.Movie(bytes(corrupted)), set()),
        "HERO_LEVEL_BUTTON_IDENTITY_REFUSED",
    )


def remapped_asset_refusals(level_donor: bytes, source_xml: bytes, remapped: bytes) -> None:
    source = gfx_codec.Movie(level_donor)
    _, info = hero_level_skin._xml_selection(source_xml, source, set())
    movie = gfx_codec.Movie(remapped)

    changed = bytearray(remapped)
    button = movie.tags[info["definition_indexes"][1058]]
    changed[button.body + 6] ^= 1
    common.expect_toolchain_refusal(
        lambda: hero_level_skin._verify_remapped_assets(source, gfx_codec.Movie(bytes(changed)), info),
        "HERO_LEVEL_REMAP_BUTTON_MISMATCH",
    )

    changed = bytearray(remapped)
    shape = movie.tags[info["definition_indexes"][168]]
    body = remapped[shape.body:shape.body + shape.len]
    token = b"\x43" + struct.pack("<H", info["mapping"][35])
    common.require(body.count(token) == 1, "unique remapped background bitmap")
    changed[shape.body + body.index(token) + 1] ^= 1
    common.expect_toolchain_refusal(
        lambda: hero_level_skin._verify_remapped_assets(source, gfx_codec.Movie(bytes(changed)), info),
        "HERO_LEVEL_REMAP_SHAPE_BITMAP_MISMATCH",
    )

    changed = bytearray(remapped)
    sprite_tag = movie.tags[info["definition_indexes"][1073]]
    placement = next(tag for tag in gfx_codec.sprite_children(remapped, sprite_tag) if tag.code == 26)
    changed[placement.body + 3] ^= 1
    common.expect_toolchain_refusal(
        lambda: hero_level_skin._verify_remapped_assets(source, gfx_codec.Movie(bytes(changed)), info),
        "HERO_LEVEL_REMAP_SPRITE_REFERENCE",
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--donor", required=True, type=Path)
    parser.add_argument("--level-donor", required=True, type=Path)
    parser.add_argument("--roster", required=True, type=Path)
    parser.add_argument("--ffdec-dir", required=True, type=Path)
    parser.add_argument("--jdk-dir", required=True, type=Path)
    parser.add_argument("--run-id", default=uuid.uuid4().hex[:10])
    parser.add_argument("--keep-output", action="store_true")
    args = parser.parse_args(argv)
    common.require(os.name == "nt", "Windows is required")
    common.validate_run_id(args.run_id)
    donor = toolchain.checked_existing(args.donor, "file", "TEST_DONOR")
    level_donor = toolchain.checked_existing(args.level_donor, "file", "TEST_LEVEL_DONOR")
    roster = toolchain.checked_existing(args.roster, "file", "TEST_ROSTER")
    ffdec = toolchain.checked_existing(args.ffdec_dir, "dir", "TEST_FFDEC")
    jdk = toolchain.checked_existing(args.jdk_dir, "dir", "TEST_JDK")
    common.require(common.identity(donor) == (producer.DONOR_BYTES, producer.DONOR_SHA256), "donor pin")
    common.require(common.identity(level_donor) == hero_level_skin.DONOR_PIN, "level donor pin")
    common.require(common.identity(roster) == producer.ROSTER, "roster pin")

    dependencies = [
        CLI, PACKAGING / "tables" / "last_stand_roster.py", PACKAGING / "movies" / "lobby_base_stage.py",
        PACKAGING / "game_input_profile.py", PACKAGING / "ui" / "__init__.py",
        PACKAGING / "ui" / "codec" / "gfx_codec.py", PACKAGING / "ui" / "codec" / "toolchain.py",
        PACKAGING / "ui" / "hero" / "hero_movie_splice.py", PACKAGING / "ui" / "hero" / "hero_level_skin.py",
        PACKAGING / "ui" / "lobby" / "lobby_level_dropdown_skin.py", PACKAGING / "ui" / "lobby" / "lobby_action_tails.py",
        PACKAGING / "ui" / "lobby" / "party_panel_interactions.py",
        hero_movie_splice.LEVEL_ACTIONS, hero_movie_splice.REWARD_ACTIONS,
        hero_movie_splice.RANK_ACTIONS, hero_movie_splice.STYLE_ACTIONS,
        LIFECYCLE_FIXTURE, toolchain.TOOLPINS, toolchain.PREFS_SOURCE, toolchain.PROBE_SOURCE,
        donor, level_donor, roster,
    ]
    before = {str(path): common.identity(path) for path in dependencies}
    stem = f"hero-{args.run_id}-"
    fixture = toolchain.create_output(toolchain.preflight_output(OUT / (stem + "fixtures")))
    wrong_donor = fixture / "wrong.gfx"
    toolchain.write_new(wrong_donor, b"unsupported donor\n")
    wrong_roster = fixture / "wrong_roster.json"
    toolchain.write_new(wrong_roster, b'{"heroes":[]}\n')
    wrong_ffdec = fixture / "wrong-ffdec"
    toolchain.make_directory(wrong_ffdec)
    wrong_jdk = fixture / "wrong-jdk"
    toolchain.make_directory(wrong_jdk)
    existing = toolchain.create_output(toolchain.preflight_output(OUT / (stem + "existing")))
    sentinel = existing / "sentinel.txt"
    toolchain.write_new(sentinel, b"preserve\n")

    good = OUT / (stem + "good")
    result = invoke(donor, level_donor, roster, ffdec, jdk, good)
    common.require(result.returncode == 0, f"hero build did not reproduce the pin: {result.stderr}")
    movie = good / "last_stand_hero_selection_panel.gfx"
    common.require(common.identity(movie) == (producer.MOVIE_BYTES, producer.MOVIE_SHA256), "movie pin")

    receipt = json.loads((good / "hero_movie_receipt.json").read_text(encoding="utf-8"))
    commands = [row["name"] for row in receipt["compiler"]["commands"]]
    expected_prefixed = [
        "OnClickRandom", "OnRememberSelection", "OnResetProfile", "Receive_SetResetProfileVisible",
        "OnClickPrestige", "OnAcceptPrestige", "OnConfirmPrestige", "OnCancelPrestige",
        "Receive_ShowPrestigeModePopup", "OnPrestigeRewardRollOver", "OnPrestigeRewardRollOut",
        "Receive_HideHeroSelect", "Receive_ShowHeroSelect", "OnClickAccept", "OnClickCancel",
        "Receive_SetDropDownSelection", "OnSelectDropDownItem", "OnRewardRollOver", "OnRewardRollOut",
    ]
    common.require(
        receipt["schema"] == "lss-hero-movie-v2"
        and receipt["status"] == "PASS_SCOPED"
        and receipt["variant"] == "lss"
        and commands == ["javac", "preferences_probe", "ffdec_import", "ffdec_swf2xml", "ffdec_xml2swf"]
        and receipt["compiler"]["memory_preferences_confirmed"] is True
        and receipt["splice_structure"]["prefixed_native_functions"] == expected_prefixed
        and receipt["splice_structure"]["native_presentation_tails"] == [
            "Receive_PopulateHeroInfo", "Receive_ShowPrestigeButton", "Receive_CanAccessHero"]
        and receipt["splice_structure"]["shared_level_style"] == [
            "LssAiStyleLevelButton", "LssAiStyleLevelDropdown"]
        and receipt["splice_structure"]["native_movie_exactly_recoverable"] is True
        and receipt["level_skin_structure"]["untouched_hero_tags"] == 607
        and receipt["level_skin_structure"]["character_collision_check"] is True
        and receipt["level_skin_structure"]["exact_inverse"] is True
        and receipt["level_skin_structure"]["native_thumb_stop_frames"] == {
            str(ident): {"source_tag_sha256": digest, "frames": 2, "action_bytes": "0700"}
            for ident, digest in hero_level_skin.THUMB_STOP_TAGS.items()}
        and receipt["level_skin_structure"]["native_scroll_buttons"] == {
            str(ident): {"source_tag_sha256": spec["sha256"], "conditional_actions": 0}
            for ident, spec in hero_level_skin.SCROLL_BUTTONS.items()}
        and receipt["level_skin_structure"]["remap_checks"] == {
            "font_imports": 2, "external_images": 23, "scroll_buttons": 2, "text_fonts": 7,
            "sprites": 35, "sprite_character_references": 68, "thumb_stop_frames": 6,
            "shapes": 26, "bitmap_fill_references": 29}
        and receipt["scope"]["ui_archive_built"] is False,
        "receipt structure and scope",
    )

    exported_source = (good / "scratch" / "source" / "scripts" / "frame_1" / "DoAction.as").read_bytes()
    compiled = (good / "scratch" / "compiled_additive.gfx").read_bytes()
    template = (good / "scratch" / "template.gfx").read_bytes()
    splice_checks(donor.read_bytes(), compiled, template, roster.read_bytes(), exported_source)
    lifecycle_fixture_checks(roster)

    source_xml = (good / "scratch" / "xml" / "original.xml").read_bytes()
    remapped_bytes = (good / "scratch" / "xml" / "remapped.swf").read_bytes()
    closure_refusals(level_donor.read_bytes(), source_xml)
    native_thumb_action_refusals(level_donor.read_bytes(), source_xml)
    remapped_asset_refusals(level_donor.read_bytes(), source_xml, remapped_bytes)

    bad = OUT / (stem + "bad-donor")
    common.assert_refusal(invoke(wrong_donor, level_donor, roster, ffdec, jdk, bad), "HERO_DONOR_IDENTITY_MISMATCH")
    common.require(not os.path.lexists(bad), "wrong donor created output")
    bad = OUT / (stem + "bad-level-donor")
    common.assert_refusal(invoke(donor, wrong_donor, roster, ffdec, jdk, bad), "HERO_LEVEL_DONOR_IDENTITY_MISMATCH")
    common.require(not os.path.lexists(bad), "wrong level donor created output")
    bad = OUT / (stem + "bad-roster")
    common.assert_refusal(invoke(donor, level_donor, wrong_roster, ffdec, jdk, bad), "HERO_ROSTER_")
    common.require(not os.path.lexists(bad), "wrong roster created output")
    bad = OUT / (stem + "bad-tool")
    common.assert_refusal(invoke(donor, level_donor, roster, wrong_ffdec, jdk, bad), "FFDEC_")
    common.require(not os.path.lexists(bad), "wrong tool created output")
    bad = OUT / (stem + "bad-jdk")
    common.assert_refusal(invoke(donor, level_donor, roster, ffdec, wrong_jdk, bad), "JDK_")
    common.require(not os.path.lexists(bad), "wrong JDK created output")
    common.assert_refusal(invoke(donor, level_donor, roster, ffdec, jdk, existing), "OUTPUT_ALREADY_EXISTS")
    common.require(sentinel.read_bytes() == b"preserve\n", "existing output changed")
    nested = fixture / "nested"
    common.assert_refusal(invoke(donor, level_donor, roster, ffdec, jdk, nested),
                          "OUTPUT_MUST_BE_DIRECT_CHILD_OF_PUBLIC_OUT")
    common.require(not os.path.lexists(nested), "nested output created")

    needle = b"img://DATA:UI"
    common.require(needle in compiled, "expected UI texture prefix in compiled additive movie")
    corrupted = compiled.replace(needle, b"img://DATA:UX", 1)
    bad = OUT / (stem + "bad-import")
    saved_compile = producer.toolchain.compile_additive_then
    try:
        def fake_xml_roundtrip(_swf, transform):
            _, info = transform(source_xml)
            return remapped_bytes, info

        def fake_compile(_tools_arg, out_arg, _tpl_arg, _src_arg, finish_fn):
            toolchain.make_directory(out_arg / "scratch")
            return None, {}, finish_fn(corrupted, fake_xml_roundtrip)

        producer.toolchain.compile_additive_then = fake_compile
        errors = io.StringIO()
        with contextlib.redirect_stderr(errors), contextlib.redirect_stdout(io.StringIO()):
            code = producer.main([
                "--donor", str(donor), "--level-donor", str(level_donor), "--roster", str(roster),
                "--ffdec-dir", str(ffdec), "--jdk-dir", str(jdk), "--output-dir", str(bad),
            ])
    finally:
        producer.toolchain.compile_additive_then = saved_compile
    failure = json.loads(errors.getvalue())
    common.require(code == 2 and failure.get("reason") == "HERO_FINAL_MOVIE_IDENTITY_MISMATCH",
                   f"wrong candidate refusal: {failure}")
    common.require(
        not os.path.lexists(bad / movie.name) and not os.path.lexists(bad / "hero_movie_receipt.json")
        and (bad / "hero_movie_failure.json").is_file(),
        "bad import published output",
    )
    common.require(before == {str(path): common.identity(path) for path in dependencies}, "dependency changed")
    if not args.keep_output:
        common.cleanup_out_prefix(stem)
    print(json.dumps({
        "status": "PASS",
        "run_id": args.run_id,
        "cases": [
            "real_hero_build", "source_generation_and_splice_inverse",
            "wrong_donor_pin", "missing_project_functions",
            "lifecycle_fixture", "closure_component_guard", "closure_id_collision",
            "thumb_stop_frames", "thumb_bad_action", "foreign_action", "init_action", "clip_action",
            "thumb_frame", "thumb_raw_pin", "missing_thumb", "foreign_font",
            "button_action", "button_states", "button_identity", "unapproved_button", "bitmap_inventory",
            "remapped_button", "remapped_bitmap", "remapped_sprite_reference",
            "wrong_donor", "wrong_level_donor", "wrong_roster", "wrong_ffdec", "wrong_jdk",
            "existing_output", "nested_output", "wrong_candidate_pin",
        ],
        "positive_output": str(good),
    }))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
