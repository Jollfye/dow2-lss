// Execute the shared ActionScript hero-selection modules with minimal AVM1 stubs.
// This verifies JS-level ownership, lifecycle, and styling math; it is not a Scaleform host test.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const publicRoot = path.resolve(__dirname, "../..");
const heroAsDir = path.join(publicRoot, "assets/shared/ui/hero_selection");
const rosterPath = process.argv[2] || path.join(publicRoot, "out/generated-inputs/lss-roster/last_stand_roster.json");
const roster = JSON.parse(fs.readFileSync(rosterPath, "utf8"));

function firstRewardBlueprint(level) {
    return level.wargear && level.wargear.length ? level.wargear[0].toLowerCase() : "";
}

function rankTexture(texPath) {
    return "img://DATA:UI\\Textures\\" + texPath.split("/").join("\\");
}

function buildAuthoredPrelude(profile, readySelectorItems = []) {
    const lines = [
        "var g_lssExperienceThresholds = " + JSON.stringify(profile.required_xp_by_level) + ";",
        readySelectorItems.length
            ? "var g_lssPortraitReadyItems = new Object();"
            : "var g_lssPortraitReadyItems;",
    ];
    for (const item of readySelectorItems) {
        lines.push(`g_lssPortraitReadyItems[${item}] = true;`);
    }
    lines.push(
        "var g_lssAuthoredRewardPaths = new Object();",
        "var g_lssAuthoredRankArt = new Object();"
    );
    for (const row of profile.heroes) {
        const key = JSON.stringify(row.blueprint.toLowerCase());
        const rewardPaths = row.levels.map(firstRewardBlueprint);
        const rankArt = row.levels.map(level => [rankTexture(level.image), rankTexture(level.background)]);
        lines.push(`g_lssAuthoredRewardPaths[${key}] = ${JSON.stringify(rewardPaths)};`);
        lines.push(`g_lssAuthoredRankArt[${key}] = ${JSON.stringify(rankArt)};`);
    }
    return lines.join("\n") + "\n";
}

function loadHeroSelectionModules(ctx, authoredPrelude) {
    vm.runInContext(authoredPrelude, ctx, {filename: "lss_authored_prelude.as"});
    for (const name of ["hero_level.as", "hero_rewards.as", "hero_rank.as", "hero_level_style.as"]) {
        const full = path.join(heroAsDir, name);
        vm.runInContext(fs.readFileSync(full, "utf8"), ctx, {filename: full});
    }
}

const authoredPrelude = buildAuthoredPrelude(roster);

// 1. Standalone styling geometry, rail alignment, and idempotence checks.
{
    const caption = (x = 12) => ({
        _x: x,
        getTextFormat: () => ({}),
        setTextFormat(format) { this.format = format; }
    });
    const rowClips = Array.from({length: 20}, (_, i) => {
        const clip = {_y: -1, _yscale: 100, up: {caption: caption(0)}};
        Object.defineProperty(clip, "_height", {get() { return (48 + i % 3) * this._yscale / 100; }});
        return clip;
    });
    const geometryItems = rowClips.map(mc => ({mc, btn: {GetButtonMovieClip: () => mc}}));
    const geometryList = {GetItem: i => geometryItems[i]};
    let rangeUpdates = 0;
    const geometryScroll = {
        OnContentChanged() {
            let y = 0;
            for (const row of rowClips) {
                assert.equal(row._y, y, "rows are positioned before native scroll refresh");
                y += row._height;
            }
            rangeUpdates++;
        }
    };
    const geometryPopup = {
        _x: 0,
        getBounds() {
            assert.equal(rangeUpdates, 1, "initial popup layout follows range refresh");
            return {xMax: 100};
        }
    };
    const geometryClip = {
        _x: 0, _y: 0, dropdown_list_mc: geometryPopup,
        background_mc: {
            getBounds: () => ({
                xMin: geometryClip._x - 15.4,
                xMax: geometryClip._x - 15.4 + 484 * 0.29,
                yMin: geometryClip._y,
                yMax: geometryClip._y + 42
            })
        },
        dropdown_button_mc: {},
        selected_item_mc: {up: {caption: caption(12)}}
    };
    const bannerBounds = {
        xMin: 372.4, xMax: 372.4 + 584 * 67024 / 65536,
        yMin: 216.1, yMax: 216.1 + 248
    };
    const geometryCtx = vm.createContext({heroes_mc: {champbanner_mc: {getBounds: () => bannerBounds}}});
    loadHeroSelectionModules(geometryCtx, authoredPrelude);
    geometryCtx.g_lssAiLevelDropdown = {
        GetMC: () => geometryClip, GetItemCount: () => 20,
        m_listBox: geometryList, m_scrollBox: geometryScroll
    };

    assert(geometryCtx.LssAiStyleLevelDropdown());
    assert.equal(rangeUpdates, 1);
    for (const row of rowClips) {
        assert.equal(row._yscale, 100, "native row height is preserved");
        assert.equal(row.up.caption._yscale, 100, "native caption scale is preserved");
    }
    assert.equal(geometryClip.selected_item_mc.up.caption._yscale, 100);
    const expectedSelectedX = 12 * 70 / 29;
    assert(Math.abs(geometryClip.selected_item_mc.up.caption._x - expectedSelectedX) < 1e-9);
    const railLeft = bannerBounds.xMin + (bannerBounds.xMax - bannerBounds.xMin) * 242 / 584;
    const railTop = bannerBounds.yMin + 52;
    const railBottom = bannerBounds.yMin + 100;
    const placed = geometryClip.background_mc.getBounds();
    const visibleLeft = placed.xMin + (placed.xMax - placed.xMin) * 2 / 484;
    const visibleTop = placed.yMin + (placed.yMax - placed.yMin) / 60;
    const visibleBottom = placed.yMin + (placed.yMax - placed.yMin) * 58 / 60;
    assert(Math.abs(visibleLeft - railLeft - 4.05) < 1e-9, "visible left inset equals top/bottom");
    assert(Math.abs(visibleTop - railTop - 4.05) < 1e-9);
    assert(Math.abs(railBottom - visibleBottom - 4.05) < 1e-9);

    geometryCtx.g_lssAiLevelLayoutReady = true;
    assert(geometryCtx.LssAiStyleLevelDropdown());
    assert.equal(rangeUpdates, 1, "presentation updates do not reset native scroll position");
    const placedAgain = geometryClip.background_mc.getBounds();
    assert(Math.abs(placedAgain.xMin - placed.xMin) < 1e-9 &&
           Math.abs(placedAgain.yMin - placed.yMin) < 1e-9 &&
           Math.abs(geometryClip.selected_item_mc.up.caption._x - expectedSelectedX) < 1e-9,
           "alignment and selected caption origin are idempotent");
}

// 2. Host + Companion lifecycle, ownership isolation, and native restoration checks.
const rankImage = () => ({path: undefined, loadMovie(value) { this.path = value; }});
const field = (text = "") => ({text});
const control = (visible = true) => ({_visible: visible});
const depthMap = new Map();
let nextDepth = 10;
const bannerBounds = {
    xMin: 372.4, xMax: 372.4 + 584 * 67024 / 65536,
    yMin: 216.1, yMax: 216.1 + 248
};
const rowClips = Array.from({length: 20}, () => ({
    _y: 0, _yscale: 100, _height: 48,
    up: {caption: {_x: 0, getTextFormat: () => ({}), setTextFormat(format) { this.format = format; }}}
}));
const createdBoxes = [];
function FakeDropDownBox(clip, nameClip, rowSymbol) {
    assert.equal(rowSymbol, "lss_hero_level_row");
    this.clip = clip;
    this.nameClip = nameClip;
    this.items = [];
    this.selected = -1;
    this.visible = true;
    this.m_listBox = {GetItem: i => ({mc: rowClips[i], btn: {GetButtonMovieClip: () => rowClips[i]}})};
    this.m_scrollBox = {OnContentChanged() {}};
    createdBoxes.push(this);
}
FakeDropDownBox.FLAG_HAS_SCROLLBOX = 1;
FakeDropDownBox.FLAG_HIDE_UP_WHEN_OVER = 2;
FakeDropDownBox.prototype.GetMC = function() { return this.clip; };
FakeDropDownBox.prototype.Clear = function() { this.items = []; };
FakeDropDownBox.prototype.AddItem = function(item) { this.items.push(item); };
FakeDropDownBox.prototype.GetItemCount = function() { return this.items.length; };
FakeDropDownBox.prototype.SelectItem = function(item) { this.selected = item; };
FakeDropDownBox.prototype.SetVisible = function(value) { this.visible = value; };

const heroes = {
    _visible: true,
    rank_txt: {_visible: true, text: "Rank", getDepth: () => -16252},
    hero_dropdown_mc: {getDepth: () => -16251, dropdown_list_mc: {_visible: false}},
    champbanner_mc: {_visible: false, getBounds: () => bannerBounds},
    xp_bar_mc: {xp_txt: field(), mask: {_width: 0}, bar: {_width: 100}},
    current_rank_img_mc: {
        _visible: true,
        frame: "elite0",
        gem_mc: {image: rankImage()},
        badge_mc: {image: rankImage()},
        gotoAndStop(frame) { this.frame = frame; }
    },
    next_rank_mc: {
        _visible: true,
        rank_reward: {text: "Next Wargear Unlock:"},
        rank_reward_mc: {icon: {image: rankImage()}}
    },
    accept_btn: {id: "accept_btn", _visible: false},
    cancel_btn: {id: "cancel_btn"},
    cannot_access_mc: {_visible: false},
    random_btn: control(true),
    remember_selection_chk: control(true),
    reset_profile_btn: control(true),
    upgrade_btn: control(true),
    elitepopup_mc: control(false),
    elite_confirm_mc: control(false),
    prestige_catch_all: control(false),
    getNextHighestDepth: () => nextDepth++,
    getInstanceAtDepth: depth => depthMap.get(depth),
    attachMovie(symbol, instanceName, depth) {
        assert.equal(symbol, "lss_hero_level_dropdown");
        assert.equal(instanceName, "lss_hero_level_dropdown");
        const mc = {
            _parent: heroes, _name: instanceName, _visible: true, _x: 0, _y: 0,
            depth,
            dropdown_list_mc: {_visible: false, _x: 0, getBounds: () => ({xMax: 100})},
            background_mc: {getBounds: () => ({
                xMin: mc._x - 15.4, xMax: mc._x - 15.4 + 484 * 0.29,
                yMin: mc._y, yMax: mc._y + 42
            })},
            dropdown_button_mc: {},
            selected_item_mc: {up: {caption: {_x: 0, getTextFormat: () => ({}), setTextFormat() {}}}},
            getDepth() { return this.depth; },
            swapDepths(target) {
                assert.equal(depthMap.get(target), undefined, "must not overwrite occupied depth");
                depthMap.delete(this.depth);
                this.depth = target;
                depthMap.set(target, this);
            },
            removeMovieClip() {
                depthMap.delete(this.depth);
                delete heroes[instanceName];
            }
        };
        depthMap.set(depth, mc);
        heroes[instanceName] = mc;
        return mc;
    },
    createEmptyMovieClip(instanceName, depth) {
        const mc = {_parent: heroes, _name: instanceName, _visible: false, depth};
        depthMap.set(depth, mc);
        heroes[instanceName] = mc;
        return mc;
    }
};
heroes.hero_dropdown_mc._parent = heroes;
depthMap.set(-16252, heroes.rank_txt);
depthMap.set(-16251, heroes.hero_dropdown_mc);

const callbacks = [];
const ctx = vm.createContext({
    heroes_mc: heroes,
    GenericDropDownBox: FakeDropDownBox,
    FEMovieLoader: {ExecuteCallback(obj, name, payload) { callbacks.push({obj, name, payload}); }}
});
loadHeroSelectionModules(ctx, authoredPrelude);

// Neutral state before any native hero info or session bind.
assert.equal(ctx.LssOwnsCompanionHero(), false);
assert.equal(ctx.LssHeroPrestigeBlocked(), false);
assert.equal(ctx.Receive_ClearLssHeroLevel(1), false);
assert.equal(ctx.Receive_UnbindLssCompanionHero(1), false);

const hero0 = roster.heroes[0];
const hero1 = roster.heroes.length > 1 ? roster.heroes[1] : roster.heroes[0];
const findRewardLevel = hero => {
    const idx = hero.levels.findIndex((lvl, i) => i < hero.levels.length - 1 && firstRewardBlueprint(hero.levels[i + 1]) !== "");
    assert(idx >= 0, "expected authored reward level for " + hero.blueprint);
    return idx + 1;
};
const hostDraftLevel = findRewardLevel(hero0);
const hostRewardBlueprint = firstRewardBlueprint(hero0.levels[hostDraftLevel]);
const compDraftLevel = findRewardLevel(hero1);
const compRewardBlueprint = firstRewardBlueprint(hero1.levels[compDraftLevel]);
const altHostLevel = hostDraftLevel < 19 ? hostDraftLevel + 1 : hostDraftLevel - 1;
const labels = Array.from({length: 20}, (_, i) => `Level ${i + 1}`);

function simulateNativeHeroInfo(item, hero, actualLevel, elite = 1) {
    ctx.LssBeforeHeroSelection(item);
    const nativeXp = roster.required_xp_by_level[actualLevel] + 50;
    const nativeReq = actualLevel < 20 ? roster.required_xp_by_level[actualLevel + 1] : nativeXp;
    const nativeWidth = nativeReq === nativeXp ? 100 : (50 / (nativeReq - roster.required_xp_by_level[actualLevel])) * 100;
    heroes.rank_txt.text = `Level ${actualLevel}`;
    heroes.xp_bar_mc.xp_txt.text = `XP: ${nativeXp} / ${nativeReq}`;
    heroes.xp_bar_mc.mask._width = nativeWidth;
    heroes.current_rank_img_mc.frame = `elite${elite}`;
    heroes.current_rank_img_mc.gem_mc.image.loadMovie("native-gem.dds");
    heroes.current_rank_img_mc.badge_mc.image.loadMovie("native-badge.dds");
    heroes.next_rank_mc.rank_reward_mc.icon.image.loadMovie("native-next.dds");
    heroes.champbanner_mc._visible = actualLevel >= 20;
    heroes.next_rank_mc._visible = actualLevel < 20;
    heroes.upgrade_btn._visible = true;
    const args = new Array(17);
    args[0] = item;
    args[1] = hero.blueprint;
    args[4] = actualLevel;
    args[5] = `Level ${actualLevel}`;
    args[9] = nativeXp;
    args[10] = nativeReq;
    args[13] = "native-next.dds";
    args[14] = "native-gem.dds";
    args[15] = "native-badge.dds";
    args[16] = elite;
    ctx.LssAfterHeroInfo(args);
    ctx.LssAfterPrestigeVisibility();
    return {
        xpText: heroes.xp_bar_mc.xp_txt.text,
        xpWidth: nativeWidth,
        rankText: heroes.rank_txt.text
    };
}

// Host mode lifecycle.
const nativeHostSnapshot = simulateNativeHeroInfo(2, hero0, hostDraftLevel, 1);
assert.equal(ctx.g_lssNativeHeroItem, 2);
assert.equal(ctx.g_lssHostProfileVisibility, undefined);
assert.equal(heroes.upgrade_btn._visible, true);
assert.equal(heroes.accept_btn._visible, false, "standalone LSS leaves accept_btn._visible untouched");

// Test depth collision guard when attaching for the first time.
const occupiedTarget = {};
depthMap.set(-16253, occupiedTarget);
assert.equal(ctx.Receive_SetLssHeroLevel(1, 101, 2, hostDraftLevel, ...labels, hero0.blueprint, hostDraftLevel), false);
assert.equal(depthMap.get(-16253), occupiedTarget);
depthMap.delete(-16253);

// Apply host level equal to actualLevel: preserves native XP caption/width while using dropdown.
assert.equal(ctx.Receive_SetLssHeroLevel(1, 101, 2, hostDraftLevel, ...labels, hero0.blueprint, hostDraftLevel), true);
assert.equal(createdBoxes.length, 1);
const dropdown = createdBoxes[0];
assert.equal(dropdown.clip.getDepth(), -16253);
assert.equal(dropdown.selected, hostDraftLevel - 1);
assert.equal(dropdown.clip._visible, true);
assert.equal(heroes.rank_txt._visible, false);
assert.equal(heroes.xp_bar_mc.xp_txt.text, nativeHostSnapshot.xpText, "native XP caption kept when draft==actual");
assert.equal(heroes.xp_bar_mc.mask._width, nativeHostSnapshot.xpWidth, "native XP width kept when draft==actual");
assert.equal(heroes.upgrade_btn._visible, false, "prestige hidden while editor active");
assert.equal(ctx.LssHeroPrestigeBlocked(), true);
assert.equal(heroes.current_rank_img_mc.frame, "elite1", "host elite timeline frame untouched");
assert.equal(heroes.current_rank_img_mc.gem_mc.image.path, rankTexture(hero0.levels[hostDraftLevel - 1].image));
assert.equal(heroes.current_rank_img_mc.badge_mc.image.path, rankTexture(hero0.levels[hostDraftLevel - 1].background));

// Next wargear presentation + hover + selection emission.
const hostIcon = "img://DATA:UI\\Textures\\host_reward_test.dds";
assert.equal(ctx.Receive_SetLssHeroNextWargear(1, 101, 2, hostDraftLevel, hero0.blueprint, hostRewardBlueprint, 7001, hostIcon), true);
assert.equal(heroes.next_rank_mc.rank_reward_mc.icon.image.path, hostIcon);
assert.equal(heroes.next_rank_mc._visible, true);
assert.equal(heroes.champbanner_mc._visible, false);

callbacks.length = 0;
assert.equal(ctx.LssRouteNextWargearHover(heroes.next_rank_mc.rank_reward_mc, true), true);
assert.deepEqual(callbacks, [{obj: heroes.next_rank_mc.rank_reward_mc, name: "OnLssNextWargearHover",
    payload: `1;101;2;${hostDraftLevel};7001;1`}]);

callbacks.length = 0;
ctx.LssOnHeroLevelSelected(dropdown.clip, altHostLevel - 1);
assert.deepEqual(callbacks, [{obj: dropdown.clip, name: "OnLssHeroLevelSelected",
    payload: `1;101;2;${hostDraftLevel};${altHostLevel}`}]);
assert.equal(dropdown.selected, hostDraftLevel - 1, "selection stays mirrored until Confirm");

// Confirm host level change: closes hover, restores native icon first, applies new XP and rank art.
callbacks.length = 0;
assert.equal(ctx.Receive_ConfirmLssHeroLevel(1, 101, 2, hostDraftLevel, altHostLevel), true);
assert.deepEqual(callbacks, [{obj: heroes.next_rank_mc.rank_reward_mc, name: "OnLssNextWargearHover",
    payload: `1;101;2;${hostDraftLevel};7001;0`}]);
assert.equal(dropdown.selected, altHostLevel - 1);
assert.equal(heroes.next_rank_mc.rank_reward_mc.icon.image.path, "native-next.dds");
const altXp = roster.required_xp_by_level[altHostLevel];
const altReq = roster.required_xp_by_level[altHostLevel + 1];
assert.equal(heroes.xp_bar_mc.xp_txt.text, `XP: ${altXp} / ${altReq}`);
assert.equal(heroes.xp_bar_mc.mask._width, 0);
assert.equal(heroes.current_rank_img_mc.gem_mc.image.path, rankTexture(hero0.levels[altHostLevel - 1].image));

// Level 20 cap behavior in host mode: champbanner_mc visible, next_rank_mc hidden, rejects next wargear.
assert.equal(ctx.Receive_ConfirmLssHeroLevel(1, 101, 2, altHostLevel, 20), true);
assert.equal(heroes.champbanner_mc._visible, true);
assert.equal(heroes.next_rank_mc._visible, false);
assert.equal(heroes.xp_bar_mc.mask._width, 100);
assert.equal(ctx.Receive_SetLssHeroNextWargear(1, 101, 2, 20, hero0.blueprint, hostRewardBlueprint, 7002, hostIcon), false);

// Host ready emits both OnLssHostPaintReady and OnLssHeroReady and returns false (!companion).
callbacks.length = 0;
assert.equal(ctx.LssOnHeroReady(heroes.accept_btn), false);
assert.deepEqual(callbacks, [
    {obj: heroes.accept_btn, name: "OnLssHostPaintReady", payload: "1"},
    {obj: heroes.accept_btn, name: "OnLssHeroReady", payload: "1;101;2;20"}
]);

// Clear host level: stale owner rejected, exact owner restores all native UI surfaces.
assert.equal(ctx.Receive_ClearLssHeroLevel(999), false);
assert.equal(ctx.Receive_ClearLssHeroLevel(101), true);
assert.equal(ctx.Receive_ClearLssHeroLevel(101), false);
assert.equal(dropdown.clip._visible, false);
assert.equal(heroes.rank_txt._visible, true);
assert.equal(heroes.xp_bar_mc.xp_txt.text, nativeHostSnapshot.xpText);
assert.equal(heroes.xp_bar_mc.mask._width, nativeHostSnapshot.xpWidth);
assert.equal(heroes.current_rank_img_mc.gem_mc.image.path, "native-gem.dds");
assert.equal(heroes.current_rank_img_mc.badge_mc.image.path, "native-badge.dds");
assert.equal(heroes.current_rank_img_mc.frame, "elite1");
assert.equal(heroes.next_rank_mc._visible, true);
assert.equal(heroes.champbanner_mc._visible, false);
assert.equal(heroes.upgrade_btn._visible, true);
assert.equal(ctx.LssHeroPrestigeBlocked(), false);

// Companion mode lifecycle + strict isolation.
assert.equal(ctx.Receive_BindLssCompanionHero(101), false, "retired owner rejected");
assert.equal(ctx.Receive_BindLssCompanionHero(200), true);
assert.equal(ctx.LssOwnsCompanionHero(), true);
for (const ctl of [heroes.random_btn, heroes.remember_selection_chk, heroes.reset_profile_btn,
                   heroes.upgrade_btn, heroes.elitepopup_mc, heroes.elite_confirm_mc, heroes.prestige_catch_all]) {
    assert.equal(ctl._visible, false, "host profile control hidden while companion bound");
}

const nativeCompSnapshot = simulateNativeHeroInfo(0, hero1, 3, 2);
for (const ctl of [heroes.random_btn, heroes.remember_selection_chk, heroes.reset_profile_btn,
                   heroes.upgrade_btn, heroes.elitepopup_mc, heroes.elite_confirm_mc, heroes.prestige_catch_all]) {
    assert.equal(ctl._visible, false, "companion hides host controls even after native prestige populate");
}
ctx.LssBeforeShowHeroSelect();
assert.equal(heroes.reset_profile_btn._visible, false);

// Companion rejects mode 1, stale owner, and host actualLevel parameter.
assert.equal(ctx.Receive_SetLssHeroLevel(1, 200, 0, compDraftLevel, ...labels, hero1.blueprint), false);
assert.equal(ctx.Receive_SetLssHeroLevel(2, 199, 0, compDraftLevel, ...labels, hero1.blueprint), false);
assert.equal(ctx.Receive_SetLssHeroLevel(2, 200, 0, compDraftLevel, ...labels, hero1.blueprint, 3), false);

assert.equal(ctx.Receive_SetLssHeroLevel(2, 200, 0, compDraftLevel, ...labels, hero1.blueprint), true);
assert.equal(createdBoxes.length, 1, "existing dropdown instance reused cleanly");
assert.equal(dropdown.selected, compDraftLevel - 1);
assert.equal(heroes.current_rank_img_mc.frame, "elite0", "companion forces base elite0 frame");
assert.equal(heroes.current_rank_img_mc.gem_mc.image.path, rankTexture(hero1.levels[compDraftLevel - 1].image));
assert.equal(heroes.rank_txt._visible, false);

const compIcon = "img://DATA:UI\\Textures\\companion_reward_test.dds";
assert.equal(ctx.Receive_SetLssHeroNextWargear(2, 200, 0, compDraftLevel, hero1.blueprint, compRewardBlueprint, 8002, compIcon), true);
assert.equal(heroes.next_rank_mc.rank_reward_mc.icon.image.path, compIcon);

// Companion Ready / Cancel callbacks.
callbacks.length = 0;
assert.equal(ctx.LssOnHeroReady(heroes.accept_btn), true);
assert.deepEqual(callbacks, [{obj: heroes.accept_btn, name: "OnLssHeroReady", payload: `2;200;0;${compDraftLevel}`}]);

callbacks.length = 0;
assert.equal(ctx.LssOnHeroCancel(heroes.cancel_btn), true);
assert.deepEqual(callbacks, [{obj: heroes.cancel_btn, name: "OnLssCancelCompanionHero", payload: "200"}]);

// Stale unbind fails; matching unbind restores host controls, native rank/frame/XP/reward.
assert.equal(ctx.Receive_UnbindLssCompanionHero(199), false);
assert.equal(ctx.Receive_UnbindLssCompanionHero(200), true);
assert.equal(ctx.LssOwnsCompanionHero(), false);
assert.equal(dropdown.clip._visible, false);
assert.equal(heroes.rank_txt._visible, true);
assert.equal(heroes.xp_bar_mc.xp_txt.text, nativeCompSnapshot.xpText);
assert.equal(heroes.xp_bar_mc.mask._width, nativeCompSnapshot.xpWidth);
assert.equal(heroes.current_rank_img_mc.frame, "elite2");
assert.equal(heroes.current_rank_img_mc.gem_mc.image.path, "native-gem.dds");
assert.equal(heroes.next_rank_mc.rank_reward_mc.icon.image.path, "native-next.dds");
assert.equal(heroes.random_btn._visible, true);
assert.equal(heroes.remember_selection_chk._visible, true);
assert.equal(heroes.reset_profile_btn._visible, true);
assert.equal(heroes.upgrade_btn._visible, true);

// Native hide while companion bound retires companion cleanly so unbind after hide is idempotent.
assert.equal(ctx.Receive_BindLssCompanionHero(300), true);
heroes._visible = false;
ctx.LssHideHeroSelect();
assert.equal(ctx.LssOwnsCompanionHero(), false);
assert.equal(ctx.Receive_UnbindLssCompanionHero(300), true);
assert.equal(ctx.Receive_BindLssCompanionHero(300), false);
assert.equal(heroes.reset_profile_btn._visible, true);

// 3 & 4. Isolated LSS vs LSSFS checks: host rank badges (1 -> 20 with elite1/elite2) and portrait Ready access.
function createIsolatedHeroFixture(readySelectorItems = []) {
    const localDepthMap = new Map();
    let localDepth = 10;
    const localRows = Array.from({length: 20}, () => ({
        _y: 0, _yscale: 100, _height: 48,
        up: {caption: {_x: 0, getTextFormat: () => ({}), setTextFormat() {}}}
    }));
    const localBoxes = [];
    function LocalDropDown(clip, nameClip, rowSymbol) {
        assert.equal(rowSymbol, "lss_hero_level_row");
        this.clip = clip;
        this.nameClip = nameClip;
        this.items = [];
        this.selected = -1;
        this.visible = true;
        this.m_listBox = {GetItem: i => ({mc: localRows[i], btn: {GetButtonMovieClip: () => localRows[i]}})};
        this.m_scrollBox = {OnContentChanged() {}};
        localBoxes.push(this);
    }
    LocalDropDown.FLAG_HAS_SCROLLBOX = 1;
    LocalDropDown.FLAG_HIDE_UP_WHEN_OVER = 2;
    LocalDropDown.prototype.GetMC = function() { return this.clip; };
    LocalDropDown.prototype.Clear = function() { this.items = []; };
    LocalDropDown.prototype.AddItem = function(item) { this.items.push(item); };
    LocalDropDown.prototype.GetItemCount = function() { return this.items.length; };
    LocalDropDown.prototype.SelectItem = function(item) { this.selected = item; };
    LocalDropDown.prototype.SetVisible = function(value) { this.visible = value; };

    const panel = {
        _visible: true,
        rank_txt: {_visible: true, text: "Rank", getDepth: () => -16252},
        hero_dropdown_mc: {getDepth: () => -16251, dropdown_list_mc: {_visible: false}},
        champbanner_mc: {_visible: false, getBounds: () => bannerBounds},
        xp_bar_mc: {xp_txt: field(), mask: {_width: 0}, bar: {_width: 100}},
        current_rank_img_mc: {
            _visible: true,
            frame: "elite0",
            gem_mc: {image: rankImage()},
            badge_mc: {image: rankImage()},
            gotoAndStop(frame) { this.frame = frame; }
        },
        next_rank_mc: {
            _visible: true,
            rank_reward: {text: "Next Wargear Unlock:"},
            rank_reward_mc: {icon: {image: rankImage()}}
        },
        accept_btn: {id: "accept_btn", _visible: false},
        cancel_btn: {id: "cancel_btn"},
        cannot_access_mc: {_visible: false},
        random_btn: control(true),
        remember_selection_chk: control(true),
        reset_profile_btn: control(true),
        upgrade_btn: control(true),
        elitepopup_mc: control(false),
        elite_confirm_mc: control(false),
        prestige_catch_all: control(false),
        getNextHighestDepth: () => localDepth++,
        getInstanceAtDepth: depth => localDepthMap.get(depth),
        attachMovie(symbol, instanceName, depth) {
            const mc = {
                _parent: panel, _name: instanceName, _visible: true, _x: 0, _y: 0,
                depth,
                dropdown_list_mc: {_visible: false, _x: 0, getBounds: () => ({xMax: 100})},
                background_mc: {getBounds: () => ({
                    xMin: mc._x - 15.4, xMax: mc._x - 15.4 + 484 * 0.29,
                    yMin: mc._y, yMax: mc._y + 42
                })},
                dropdown_button_mc: {},
                selected_item_mc: {up: {caption: {_x: 0, getTextFormat: () => ({}), setTextFormat() {}}}},
                getDepth() { return this.depth; },
                swapDepths(target) {
                    assert.equal(localDepthMap.get(target), undefined);
                    localDepthMap.delete(this.depth);
                    this.depth = target;
                    localDepthMap.set(target, this);
                },
                removeMovieClip() {
                    localDepthMap.delete(this.depth);
                    delete panel[instanceName];
                }
            };
            localDepthMap.set(depth, mc);
            panel[instanceName] = mc;
            return mc;
        },
        createEmptyMovieClip(instanceName, depth) {
            const mc = {_parent: panel, _name: instanceName, _visible: false, depth};
            localDepthMap.set(depth, mc);
            panel[instanceName] = mc;
            return mc;
        }
    };
    panel.hero_dropdown_mc._parent = panel;
    localDepthMap.set(-16252, panel.rank_txt);
    localDepthMap.set(-16251, panel.hero_dropdown_mc);

    const localCallbacks = [];
    const localCtx = vm.createContext({
        heroes_mc: panel,
        GenericDropDownBox: LocalDropDown,
        FEMovieLoader: {ExecuteCallback(obj, name, payload) { localCallbacks.push({obj, name, payload}); }}
    });
    loadHeroSelectionModules(localCtx, buildAuthoredPrelude(roster, readySelectorItems));

    function populateNative(item, hero, actualLevel, elite) {
        localCtx.LssBeforeHeroSelection(item);
        const nativeXp = roster.required_xp_by_level[actualLevel] + 50;
        const nativeReq = actualLevel < 20 ? roster.required_xp_by_level[actualLevel + 1] : nativeXp;
        panel.rank_txt.text = `Level ${actualLevel}`;
        panel.xp_bar_mc.xp_txt.text = `XP: ${nativeXp} / ${nativeReq}`;
        panel.xp_bar_mc.mask._width = nativeReq === nativeXp ? 100 : 25;
        panel.current_rank_img_mc.frame = `elite${elite}`;
        panel.current_rank_img_mc.gem_mc.image.loadMovie("native-gem.dds");
        panel.current_rank_img_mc.badge_mc.image.loadMovie("native-badge.dds");
        panel.next_rank_mc.rank_reward_mc.icon.image.loadMovie("native-next.dds");
        panel.champbanner_mc._visible = actualLevel >= 20;
        panel.next_rank_mc._visible = actualLevel < 20;
        const args = new Array(17);
        args[0] = item;
        args[1] = hero.blueprint;
        args[4] = actualLevel;
        args[5] = `Level ${actualLevel}`;
        args[9] = nativeXp;
        args[10] = nativeReq;
        args[13] = "native-next.dds";
        args[14] = "native-gem.dds";
        args[15] = "native-badge.dds";
        args[16] = elite;
        localCtx.LssAfterHeroInfo(args);
        localCtx.LssAfterPrestigeVisibility();
        return args;
    }

    return {panel, boxes: localBoxes, callbacks: localCallbacks, ctx: localCtx, populateNative};
}

function verifyHostRankBadgeProgression(fixture, hero, item, ownerBase, elite) {
    const {panel, ctx, populateNative} = fixture;
    const expectedFrame = `elite${elite}`;
    const args = populateNative(item, hero, 5, elite);
    assert.equal(panel.current_rank_img_mc.frame, expectedFrame);

    assert.equal(ctx.Receive_SetLssHeroLevel(1, ownerBase, item, 1, ...labels, hero.blueprint, 5), true);
    assert.equal(panel.current_rank_img_mc.frame, expectedFrame, `host ${expectedFrame} kept at level 1`);
    assert.equal(panel.current_rank_img_mc.gem_mc.image.path, rankTexture(hero.levels[0].image));
    assert.equal(panel.current_rank_img_mc.badge_mc.image.path, rankTexture(hero.levels[0].background));

    assert.equal(ctx.Receive_ConfirmLssHeroLevel(1, ownerBase, item, 1, 20), true);
    assert.equal(panel.current_rank_img_mc.frame, expectedFrame, `host ${expectedFrame} kept at level 20`);
    assert.equal(panel.current_rank_img_mc.gem_mc.image.path, rankTexture(hero.levels[19].image));
    assert.equal(panel.current_rank_img_mc.badge_mc.image.path, rankTexture(hero.levels[19].background));

    // Re-populating native info for the same host hero preserves draft rank art and elite frame.
    ctx.LssAfterHeroInfo(args);
    assert.equal(panel.current_rank_img_mc.frame, expectedFrame);
    assert.equal(panel.current_rank_img_mc.gem_mc.image.path, rankTexture(hero.levels[19].image));
    assert.equal(panel.current_rank_img_mc.badge_mc.image.path, rankTexture(hero.levels[19].background));

    assert.equal(ctx.Receive_ClearLssHeroLevel(ownerBase), true);
    assert.equal(panel.current_rank_img_mc.frame, expectedFrame, `host ${expectedFrame} restored on clear`);
    assert.equal(panel.current_rank_img_mc.gem_mc.image.path, "native-gem.dds");
    assert.equal(panel.current_rank_img_mc.badge_mc.image.path, "native-badge.dds");
}

// 3. Standalone LSS host rank badges (1 -> 20 with elite1 & elite2) and Ready visibility untouched.
{
    const lssFixture = createIsolatedHeroFixture([]);
    assert.equal(lssFixture.ctx.g_lssPortraitReadyItems, undefined);
    lssFixture.panel.accept_btn._visible = false;
    lssFixture.panel.cannot_access_mc._visible = true;
    lssFixture.populateNative(3, hero0, 5, 1);
    lssFixture.ctx.LssBeforeShowHeroSelect();
    assert.equal(lssFixture.panel.accept_btn._visible, false, "LSS keeps native accept_btn._visible");
    assert.equal(lssFixture.panel.cannot_access_mc._visible, true, "LSS keeps native cannot_access_mc._visible");
    lssFixture.panel.cannot_access_mc._visible = false;

    verifyHostRankBadgeProgression(lssFixture, hero0, 0, 501, 1);
    verifyHostRankBadgeProgression(lssFixture, hero1, 1, 502, 2);
}

// 4. LSSFS g_lssPortraitReadyItems (0..7 unlocked, 8..9 locked) + host rank badges (1 -> 20 with elite1/elite2).
{
    const fsFixture = createIsolatedHeroFixture([0, 1, 2, 3, 4, 5, 6, 7]);
    const {panel, boxes, ctx, populateNative} = fsFixture;

    // Initial entry with accept_btn hidden (matching stock FS 0.81 DoAction startup): item 0 unlocks Ready.
    assert.equal(panel.accept_btn._visible, false);
    populateNative(0, hero0, 1, 1);
    assert.equal(panel.accept_btn._visible, true, "LSSFS initial entry reveals Ready for item 0");
    assert.equal(panel.cannot_access_mc._visible, false);
    ctx.LssBeforeShowHeroSelect();
    assert.equal(panel.accept_btn._visible, true);

    // Every unlocked portrait item 0..7 enables accept_btn and hides cannot_access_mc.
    for (let item = 0; item <= 7; item++) {
        panel.accept_btn._visible = false;
        panel.cannot_access_mc._visible = true;
        populateNative(item, hero0, 5, 1);
        assert.equal(panel.accept_btn._visible, true, `LSSFS item ${item} sets accept_btn._visible = true`);
        assert.equal(panel.cannot_access_mc._visible, false, `LSSFS item ${item} sets cannot_access_mc._visible = false`);
        ctx.LssBeforeShowHeroSelect();
        assert.equal(panel.accept_btn._visible, true);
        assert.equal(panel.cannot_access_mc._visible, false);
    }

    verifyHostRankBadgeProgression(fsFixture, hero0, 0, 601, 1);
    verifyHostRankBadgeProgression(fsFixture, hero1, 3, 602, 2);

    // Bind host level editor on item 3, then switch to locked items 8 & 9: Ready hides and level dropdown clears.
    populateNative(3, hero0, 5, 2);
    assert.equal(ctx.Receive_SetLssHeroLevel(1, 603, 3, 12, ...labels, hero0.blueprint, 5), true);
    assert.equal(boxes[0].clip._visible, true);
    for (const lockedItem of [8, 9]) {
        populateNative(lockedItem, hero0, 1, 0);
        assert.equal(panel.accept_btn._visible, false, `LSSFS locked item ${lockedItem} hides accept_btn`);
        assert.equal(panel.cannot_access_mc._visible, true, `LSSFS locked item ${lockedItem} shows cannot_access_mc`);
        assert.equal(boxes[0].clip._visible, false, "locked hero clears active level dropdown");
        assert.equal(ctx.Receive_SetLssHeroLevel(1, 604, lockedItem, 1, ...labels, hero0.blueprint, 1), false);
    }

    // Returning from locked item 9 directly to item 3 restores Ready and hides cannot_access_mc.
    populateNative(3, hero0, 5, 2);
    assert.equal(panel.accept_btn._visible, true);
    assert.equal(panel.cannot_access_mc._visible, false);

    // Companion hero selection in LSSFS also ensures Ready stays visible for unlocked items 0..7.
    assert.equal(ctx.Receive_BindLssCompanionHero(700), true);
    panel.accept_btn._visible = false;
    panel.cannot_access_mc._visible = true;
    populateNative(0, hero1, 3, 2);
    assert.equal(panel.accept_btn._visible, true);
    assert.equal(panel.cannot_access_mc._visible, false);
    assert.equal(panel.reset_profile_btn._visible, false);
    assert.equal(ctx.Receive_UnbindLssCompanionHero(700), true);
}

console.log(JSON.stringify({status: "PASS", fixture: "c2_hero_editor_lifecycle"}));
