"""Final Stand random hero pool ordering tests."""
from __future__ import annotations

from pathlib import Path
import sys

import pytest

_TESTS_ROOT = Path(__file__).resolve().parents[1]
_PACKAGING_ROOT = Path(__file__).resolve().parents[2] / "packaging"
for _extra in (_TESTS_ROOT, _PACKAGING_ROOT):
    if str(_extra) not in sys.path:
        sys.path.insert(0, str(_extra))

from allure_helpers import allure, attach_json, check_eq, hide_params  # noqa: E402
from final_stand.final_stand_roster import playable_random_squads  # noqa: E402


@pytest.fixture
@allure.title("Synthetic Final Stand hero catalogue")
def roster_catalogue(request: pytest.FixtureRequest) -> dict[str, list[dict[str, str]]]:
    with allure.step("Prepare synthetic catalogue of 12 heroes (8 playable, 4 locked)"):
        rows = [{"blueprint": f"sbps/hero_{index}"} for index in range(12)]
        roster = {"heroes": rows}
        attach_json("Synthetic hero catalogue (8 playable + 4 locked)", roster)

    def cleanup() -> None:
        with allure.step("Release temporary hero catalogue"):
            rows.clear()

    request.addfinalizer(cleanup)
    return roster


@allure.epic("Hero Editor & Wargear")
@allure.feature("Final Stand Random Hero Pool")
@allure.story("Bot Index Preservation & Playable Pool Ordering")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "final-stand", "roster")
@allure.title("Random hero pool preserves bot indexes ({scenario})")
@allure.description(
    "When players queue with random heroes in Final Stand, the lobby selector exposes 8 playable heroes "
    "out of the 12-entry catalogue while excluding the 4 unavailable entries, and network peers exchange "
    "heroes by pool index.\n\n"
    "This test verifies that:\n\n"
    "1. the bot script's existing hero indexes remain at the exact leading positions of `kRandomSquads`;\n"
    "2. any remaining playable heroes are appended afterward in native selector order;\n"
    "3. the final pool contains all 8 playable heroes without duplicates or locked entries.\n\n"
    "**Technical terms:**\n\n"
    "1. `playable_random_squads` — packaging builder that orders playable hero blueprints for `kRandomSquads`.\n"
    "2. `FS_READY_SELECTOR_ITEMS` — tuple of 8 enabled hero selector indexes `(0..7)` in Final Stand.\n"
    "3. `sbp` — squad blueprint path exchanged across OPEN/AI peers by pool index."
)
@pytest.mark.parametrize(
    ("scenario", "bot_indexes", "expected_remaining"),
    [
        ("FS 5-bot baseline", (2, 1, 3, 5, 6), (0, 4, 7)),
        ("1-bot minimal boundary", (4,), (0, 1, 2, 3, 5, 6, 7)),
        ("8-bot full pool boundary", (3, 0, 7, 2, 5, 1, 6, 4), ()),
    ],
)
@hide_params("expected_remaining")
def test_random_pool_includes_every_enabled_hero_and_preserves_bot_indexes(
    roster_catalogue: dict[str, list[dict[str, str]]],
    scenario: str,
    bot_indexes: tuple[int, ...],
    expected_remaining: tuple[int, ...],
) -> None:
    rows = roster_catalogue["heroes"]

    with allure.step("Build bot hero list from configured selector indexes"):
        bots = [{"sbp": rows[index]["blueprint"]} for index in bot_indexes]
        attach_json(
            "Input bot hero order",
            {"scenario": scenario, "bot_indexes": list(bot_indexes), "bots": bots},
        )

    with allure.step("Compute playable random hero pool"):
        pool = playable_random_squads(bots, roster_catalogue)
        attach_json(
            "Computed playable random hero pool",
            {"pool_count": len(pool), "pool": pool},
        )

    expected_prefix = [bot["sbp"] for bot in bots]
    expected_tail = [rows[index]["blueprint"] for index in expected_remaining]
    expected_all_playable = [row["blueprint"] for row in rows[:8]]

    with allure.step("Verify bot prefix order and trailing playable heroes"):
        check_eq("Pool length equals 8 playable heroes", len(pool), 8)
        check_eq(
            f"Leading {len(bots)} pool slots preserve exact bot index order",
            pool[: len(bots)],
            expected_prefix,
        )
        check_eq(
            f"Trailing {len(expected_remaining)} pool slots append remaining enabled heroes in selector order",
            pool[len(bots) :],
            expected_tail,
        )
        check_eq(
            "Final pool contains all 8 playable heroes and excludes locked entries 8..11",
            sorted(pool),
            sorted(expected_all_playable),
        )


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__, "-v"]))
