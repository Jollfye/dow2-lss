var g_lssAiLevelDropdown;
var g_lssAiLevelLayoutReady = false;
var g_lssHeroLevel;
var g_lssRetiredHeroLevelOwner = 0;
var g_lssCompanionHeroOwner = 0;
var g_lssHiddenCompanionHeroOwner = 0;
var g_lssNativeHeroItem;
var g_lssNativeExperience;
var g_lssHostProfileVisibility;

function LssHeroLevelInteger(value)
{
   return typeof(value) == "number" && isFinite(value) && Math.floor(value) == value;
}

function LssOwnsCompanionHero()
{
   return g_lssCompanionHeroOwner > g_lssRetiredHeroLevelOwner;
}

function LssHeroPrestigeBlocked()
{
   return LssOwnsCompanionHero() || g_lssHeroLevel != undefined;
}

function LssHeroLevelOwnerMatches(mode,owner)
{
   return !LssOwnsCompanionHero() || (mode === 2 && owner === g_lssCompanionHeroOwner);
}

function LssRetireHeroLevelOwner(owner)
{
   if(owner > g_lssRetiredHeroLevelOwner) g_lssRetiredHeroLevelOwner = owner;
}

function LssCaptureHostProfileControl(control)
{
   return control == undefined ? undefined : {control:control,visible:control._visible};
}

function LssSetHostProfileControlVisibility(control,saved,hide)
{
   if(saved != undefined && control != undefined && control == saved.control)
      control._visible = hide ? false : saved.visible;
}

function LssCaptureHostProfileVisibility()
{
   if(g_lssHostProfileVisibility == undefined && heroes_mc != undefined)
   {
      g_lssHostProfileVisibility = {
         random:LssCaptureHostProfileControl(heroes_mc.random_btn),
         remember:LssCaptureHostProfileControl(heroes_mc.remember_selection_chk),
         reset:LssCaptureHostProfileControl(heroes_mc.reset_profile_btn),
         prestige:LssCaptureHostProfileControl(heroes_mc.upgrade_btn),
         popup:LssCaptureHostProfileControl(heroes_mc.elitepopup_mc),
         confirm:LssCaptureHostProfileControl(heroes_mc.elite_confirm_mc),
         catchAll:LssCaptureHostProfileControl(heroes_mc.prestige_catch_all)
      };
   }
}

function LssHideHostProfileControls()
{
   var saved = g_lssHostProfileVisibility;
   if(saved == undefined || heroes_mc == undefined) return;
   LssSetHostProfileControlVisibility(heroes_mc.random_btn,saved.random,true);
   LssSetHostProfileControlVisibility(heroes_mc.remember_selection_chk,saved.remember,true);
   LssSetHostProfileControlVisibility(heroes_mc.reset_profile_btn,saved.reset,true);
   LssSetHostProfileControlVisibility(heroes_mc.upgrade_btn,saved.prestige,true);
   LssSetHostProfileControlVisibility(heroes_mc.elitepopup_mc,saved.popup,true);
   LssSetHostProfileControlVisibility(heroes_mc.elite_confirm_mc,saved.confirm,true);
   LssSetHostProfileControlVisibility(heroes_mc.prestige_catch_all,saved.catchAll,true);
}

function LssRestoreHostProfileVisibility()
{
   var saved = g_lssHostProfileVisibility;
   if(saved != undefined)
   {
      if(heroes_mc != undefined)
      {
         LssSetHostProfileControlVisibility(heroes_mc.random_btn,saved.random,false);
         LssSetHostProfileControlVisibility(heroes_mc.remember_selection_chk,saved.remember,false);
         LssSetHostProfileControlVisibility(heroes_mc.reset_profile_btn,saved.reset,false);
         LssSetHostProfileControlVisibility(heroes_mc.upgrade_btn,saved.prestige,false);
         LssSetHostProfileControlVisibility(heroes_mc.elitepopup_mc,saved.popup,false);
         LssSetHostProfileControlVisibility(heroes_mc.elite_confirm_mc,saved.confirm,false);
         LssSetHostProfileControlVisibility(heroes_mc.prestige_catch_all,saved.catchAll,false);
      }
      g_lssHostProfileVisibility = undefined;
   }
}

function LssSetHeroLevelVisible(visible)
{
   if(g_lssAiLevelDropdown == undefined) return;
   var clip = g_lssAiLevelDropdown.GetMC();
   if(!visible) clip.dropdown_list_mc._visible = false;
   g_lssAiLevelDropdown.SetVisible(visible);
   clip._visible = visible;
}

function LssExperienceControlsMatch(saved)
{
   return saved != undefined && heroes_mc != undefined && heroes_mc.xp_bar_mc != undefined &&
      heroes_mc.xp_bar_mc.xp_txt == saved.text && heroes_mc.xp_bar_mc.mask == saved.mask &&
      heroes_mc.xp_bar_mc.bar == saved.bar;
}

function LssRestoreHeroExperience()
{
   var saved = g_lssNativeExperience;
   if(!LssExperienceControlsMatch(saved) || saved.applied == undefined) return;
   if(saved.text.text == saved.applied.caption) saved.text.text = saved.caption;
   if(saved.mask._width == saved.applied.width) saved.mask._width = saved.width;
   saved.applied = undefined;
}

function LssApplyHeroExperience()
{
   var current = g_lssHeroLevel;
   var saved = g_lssNativeExperience;
   if(current == undefined || current.item !== g_lssNativeHeroItem ||
      !LssExperienceControlsMatch(saved)) return;
   if(!LssOwnsCompanionHero() && current.actualLevel != undefined &&
      current.level === current.actualLevel)
   {
      LssRestoreHeroExperience();
      return;
   }
   var points = g_lssExperienceThresholds;
   var xp = points[current.level];
   var required = current.level + 1 == points.length ? xp : points[current.level + 1];
   if(LssApplyExperienceFields({current:xp,required:required,previous:xp},saved))
      saved.applied = {caption:saved.text.text,width:saved.mask._width};
}

function LssClearHeroLevel()
{
   var current = g_lssHeroLevel;
   g_lssHeroLevel = undefined;
   LssSetHeroLevelVisible(false);
   LssRestoreHeroExperience();
   LssRestoreHeroRankArt();
   if(current == undefined) return;
   // The same companion owner can choose another native roster item.
   if(current.owner !== g_lssCompanionHeroOwner) LssRetireHeroLevelOwner(current.owner);
   if(heroes_mc.rank_txt == current.rank) current.rank._visible = current.rankVisible;
   LssRestoreRewardVisibility();
   LssClearNextWargear(current);
}

function Receive_ClearLssHeroLevel(owner)
{
   if(g_lssHeroLevel == undefined || owner !== g_lssHeroLevel.owner) return false;
   LssClearHeroLevel();
   LssRenderHeroRankArt();
   return true;
}

function LssCloseHeroSelect()
{
   var owner = g_lssCompanionHeroOwner;
   LssClearHeroLevel();
   if(owner !== g_lssCompanionHeroOwner) return;
   g_lssNativeHeroItem = undefined;
   g_lssNativeExperience = undefined;
   g_lssNativeHeroRank = undefined;
   g_lssNativeNextWargear = undefined;
   g_lssNativeRewardVisibility = undefined;
}

function Receive_BindLssCompanionHero(owner)
{
   if(!LssHeroLevelInteger(owner) || owner <= g_lssRetiredHeroLevelOwner || owner > 4294967295) return false;
   if(LssOwnsCompanionHero()) return owner === g_lssCompanionHeroOwner;
   if(g_lssHeroLevel != undefined && owner <= g_lssHeroLevel.owner) return false;
   g_lssHiddenCompanionHeroOwner = 0;
   g_lssCompanionHeroOwner = owner;
   LssClearHeroLevel();
   LssCaptureHostProfileVisibility();
   LssHideHostProfileControls();
   LssRenderHeroRankArt();
   return g_lssCompanionHeroOwner === owner;
}

function LssSyncPortraitHeroAccess(item)
{
   if(g_lssPortraitReadyItems == undefined || heroes_mc == undefined) return;
   var accessible = item != undefined && g_lssPortraitReadyItems[item] === true;
   if(heroes_mc.cannot_access_mc != undefined)
      heroes_mc.cannot_access_mc._visible = !accessible;
   if(heroes_mc.accept_btn != undefined)
      heroes_mc.accept_btn._visible = accessible;
}

function LssBeforeShowHeroSelect()
{
   g_lssHiddenCompanionHeroOwner = 0;
   if(LssOwnsCompanionHero())
   {
      LssCaptureHostProfileVisibility();
      LssHideHostProfileControls();
   }
   if(g_lssNativeHeroItem != undefined)
      LssSyncPortraitHeroAccess(g_lssNativeHeroItem);
   LssRenderHeroRankArt();
}

function LssReleaseCompanionHero(owner)
{
   LssCloseHeroSelect();
   if(owner !== g_lssCompanionHeroOwner) return false;
   LssRestoreHostProfileVisibility();
   LssRetireHeroLevelOwner(owner);
   g_lssCompanionHeroOwner = 0;
   return true;
}

function LssHideHeroSelect()
{
   if(!LssOwnsCompanionHero())
   {
      LssCloseHeroSelect();
      return;
   }
   var owner = g_lssCompanionHeroOwner;
   if(LssReleaseCompanionHero(owner)) g_lssHiddenCompanionHeroOwner = owner;
}

function Receive_UnbindLssCompanionHero(owner)
{
   if(LssOwnsCompanionHero())
      return owner === g_lssCompanionHeroOwner && LssReleaseCompanionHero(owner);
   return owner !== 0 && owner === g_lssHiddenCompanionHeroOwner &&
      owner === g_lssRetiredHeroLevelOwner && heroes_mc != undefined && !heroes_mc._visible;
}

function LssBeforeHeroSelection(item)
{
   if(g_lssNativeHeroItem != undefined && item !== g_lssNativeHeroItem)
   {
      LssCloseHeroSelect();
      LssRenderHeroRankArt();
   }
}

function LssAfterCanAccessHero()
{
   if(heroes_mc != undefined && heroes_mc.cannot_access_mc != undefined &&
      heroes_mc.cannot_access_mc._visible)
      LssClearHeroLevel();
}

function LssAfterHeroInfo(nativeArgs)
{
   // The native receiver has just written these controls.
   g_lssNativeExperience = undefined;
   LssCaptureNativeHeroRank(nativeArgs);
   LssCaptureNativeNextWargear(nativeArgs[13]);
   var item = nativeArgs[0];
   g_lssNativeHeroItem = LssHeroLevelInteger(item) && item >= 0 ? item : undefined;
   LssSyncPortraitHeroAccess(g_lssNativeHeroItem);
   if(g_lssHeroLevel != undefined && g_lssHeroLevel.item !== g_lssNativeHeroItem)
      LssClearHeroLevel();

   if(LssOwnsCompanionHero())
   {
      LssCaptureHostProfileVisibility();
      LssHideHostProfileControls();
   }

   var box = heroes_mc.xp_bar_mc;
   if(box != undefined && box.xp_txt != undefined && box.mask != undefined && box.bar != undefined &&
      isFinite(Number(nativeArgs[9])) && isFinite(Number(nativeArgs[10])))
   {
      g_lssNativeExperience = {caption:String(box.xp_txt.text),width:box.mask._width,
         current:String(nativeArgs[9]),required:String(nativeArgs[10]),text:box.xp_txt,mask:box.mask,bar:box.bar};
      LssApplyHeroExperience();
   }
   LssRenderHeroRankArt();
   LssRenderNextWargear();
}

function LssOnHeroLevelSelected(obj,index)
{
   var current = g_lssHeroLevel;
   if(current == undefined || !heroes_mc._visible || !g_lssAiLevelDropdown.GetMC()._visible ||
      !LssHeroLevelInteger(index) || index < 0 || index >= current.labels.length ||
      index + 1 == current.level) return;
   FEMovieLoader.ExecuteCallback(obj,"OnLssHeroLevelSelected",
      [current.mode,current.owner,current.item,current.level,index + 1].join(";"));
   current = g_lssHeroLevel;
   if(current != undefined) g_lssAiLevelDropdown.SelectItem(current.level - 1);
   if(current != undefined) LssAiStyleLevelButton(g_lssAiLevelDropdown.GetMC().selected_item_mc,true);
}

function LssHeroLevelIsCurrent(current)
{
   return current != undefined && current.item === g_lssNativeHeroItem &&
      LssHeroLevelOwnerMatches(current.mode,current.owner) &&
      heroes_mc != undefined && heroes_mc._visible && heroes_mc.rank_txt === current.rank &&
      (heroes_mc.cannot_access_mc == undefined || !heroes_mc.cannot_access_mc._visible) &&
      g_lssAiLevelDropdown != undefined && g_lssAiLevelDropdown.GetMC()._visible;
}

function LssOnHeroReady(obj)
{
   var owned = LssOwnsCompanionHero();
   var current = g_lssHeroLevel;
   var accept = heroes_mc != undefined && heroes_mc.accept_btn != undefined && obj === heroes_mc.accept_btn;
   if(accept && !owned)
      FEMovieLoader.ExecuteCallback(obj,"OnLssHostPaintReady","1");
   if(accept && LssHeroLevelIsCurrent(current))
      FEMovieLoader.ExecuteCallback(obj,"OnLssHeroReady",
         [current.mode,current.owner,current.item,current.level].join(";"));
   return owned;
}

function LssOnHeroCancel(obj)
{
   if(!LssOwnsCompanionHero())
   {
      LssCloseHeroSelect();
      return false;
   }
   var owner = g_lssCompanionHeroOwner;
   if(heroes_mc != undefined && heroes_mc._visible && heroes_mc.cancel_btn != undefined && obj === heroes_mc.cancel_btn)
      FEMovieLoader.ExecuteCallback(obj,"OnLssCancelCompanionHero",String(owner));
   return true;
}

function LssEnsureHeroLevelDropdown()
{
   if(g_lssAiLevelDropdown != undefined)
   {
      var existing = g_lssAiLevelDropdown.GetMC();
      return existing == heroes_mc.lss_hero_level_dropdown &&
         (heroes_mc.hero_dropdown_mc == undefined || LssAiPlaceLevelBelowHero(existing));
   }
   var clip = heroes_mc.attachMovie("lss_hero_level_dropdown","lss_hero_level_dropdown",
                                    heroes_mc.getNextHighestDepth());
   if(clip == undefined) return false;
   if(heroes_mc.hero_dropdown_mc != undefined && !LssAiPlaceLevelBelowHero(clip))
   {
      clip.removeMovieClip();
      return false;
   }
   clip._visible = false;
   var name = heroes_mc.createEmptyMovieClip("lss_hero_level_name",heroes_mc.getNextHighestDepth());
   if(name == undefined)
   {
      clip.removeMovieClip();
      return false;
   }
   g_lssAiLevelDropdown = new GenericDropDownBox(clip,name,"lss_hero_level_row",
      LssOnHeroLevelSelected,undefined,
      GenericDropDownBox.FLAG_HAS_SCROLLBOX + GenericDropDownBox.FLAG_HIDE_UP_WHEN_OVER);
   LssSetHeroLevelVisible(false);
   return true;
}

function LssHeroLevelLabelsMatch(current,labels)
{
   if(current == undefined || current.labels.length != labels.length) return false;
   for(var i = 0; i < labels.length; i++)
      if(current.labels[i] != labels[i]) return false;
   return true;
}

function LssApplyHeroLevel(current,level)
{
   if(current.level != undefined && current.level !== level)
   {
      var previousLevel = current.level;
      LssClearNextWargear(current);
      if(g_lssHeroLevel !== current || current.level !== previousLevel) return false;
   }
   current.level = level;
   g_lssHeroLevel = current;
   g_lssAiLevelDropdown.SelectItem(level - 1);
   LssAiStyleLevelButton(g_lssAiLevelDropdown.GetMC().selected_item_mc,true);
   current.rank._visible = false;
   LssSetHeroLevelVisible(true);
   LssApplyHeroExperience();
   LssRenderHeroRankArt();
   LssRenderNextWargear();
   return g_lssHeroLevel === current && current.level === level;
}

function Receive_ConfirmLssHeroLevel(mode,owner,item,previousLevel,level)
{
   var current = g_lssHeroLevel;
   if(!LssHeroLevelIsCurrent(current) || mode !== current.mode || owner !== current.owner ||
      item !== current.item ||
      previousLevel !== current.level || level === previousLevel ||
      !LssHeroLevelInteger(level) || level < 1 || level > current.labels.length) return false;
   return LssApplyHeroLevel(current,level);
}

function Receive_SetLssHeroLevel(mode,owner,item,level)
{
   var count = g_lssExperienceThresholds.length - 1;
   var end = count + 4;
   var companion = LssOwnsCompanionHero();
   var rankArt;
   var actualLevel;
   if(arguments.length == end + 1 || (!companion && arguments.length == end + 2))
   {
      var blueprint = arguments[end];
      if(typeof(blueprint) != "string") return false;
      rankArt = g_lssAuthoredRankArt[blueprint.split("\\").join("/").toLowerCase()];
      if(rankArt == undefined) return false;
      if(arguments.length == end + 2)
      {
         actualLevel = arguments[end + 1];
         if(!LssHeroLevelInteger(actualLevel) || actualLevel < 1 || actualLevel > count)
            return false;
      }
   }
   else if(arguments.length != end) return false;
   if((mode !== 1 && mode !== 2) || !LssHeroLevelInteger(owner) || owner <= g_lssRetiredHeroLevelOwner ||
      !LssHeroLevelOwnerMatches(mode,owner) ||
      item !== g_lssNativeHeroItem || item == undefined || !LssHeroLevelInteger(level) ||
      level < 1 || level > count ||
      heroes_mc == undefined || !heroes_mc._visible || heroes_mc.rank_txt == undefined ||
      (heroes_mc.cannot_access_mc != undefined && heroes_mc.cannot_access_mc._visible)) return false;
   var labels = new Array();
   for(var i = 4; i < end; i++)
   {
      if(typeof(arguments[i]) != "string" || arguments[i].length == 0) return false;
      labels.push(arguments[i]);
   }

   var current = g_lssHeroLevel;
   if(current != undefined && (owner < current.owner ||
      (owner == current.owner && (mode != current.mode || item != current.item ||
       rankArt !== current.rankArt || actualLevel !== current.actualLevel)))) return false;
   if(current != undefined && owner != current.owner)
   {
      LssClearHeroLevel();
      current = undefined;
   }
   if(!LssEnsureHeroLevelDropdown()) return false;
   if(!LssHeroLevelLabelsMatch(current,labels))
   {
      LssSetHeroLevelVisible(false);
      g_lssAiLevelDropdown.Clear();
      for(i = 0; i < labels.length; i++) g_lssAiLevelDropdown.AddItem(labels[i],true);
      g_lssAiLevelLayoutReady = false;
   }
   g_lssAiLevelLayoutReady = LssAiStyleLevelDropdown();
   if(!g_lssAiLevelLayoutReady || g_lssAiLevelDropdown.GetItemCount() != count)
   {
      LssClearHeroLevel();
      LssRenderHeroRankArt();
      return false;
   }

   if(current == undefined)
      current = {mode:mode,owner:owner,item:item,rank:heroes_mc.rank_txt,rankVisible:heroes_mc.rank_txt._visible,
         rankArt:rankArt,actualLevel:actualLevel};
   current.labels = labels;
   return LssApplyHeroLevel(current,level);
}
