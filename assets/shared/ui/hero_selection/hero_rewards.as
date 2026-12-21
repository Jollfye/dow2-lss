var g_lssNativeNextWargear;
var g_lssNativeRewardVisibility;

function LssCaptureNativeNextWargear(icon)
{
   g_lssNativeNextWargear = undefined;
   var panel = heroes_mc.next_rank_mc;
   if(panel == undefined || panel.rank_reward == undefined ||
      panel.rank_reward_mc == undefined || panel.rank_reward_mc.icon == undefined ||
      panel.rank_reward_mc.icon.image == undefined || typeof(icon) != "string") return;
   g_lssNativeNextWargear = {panel:panel,label:panel.rank_reward,image:panel.rank_reward_mc.icon.image,icon:icon};
}

function LssNextWargearControlsMatch(saved)
{
   var panel = heroes_mc.next_rank_mc;
   return saved != undefined && panel != undefined && panel == saved.panel &&
      panel.rank_reward == saved.label &&
      panel.rank_reward_mc != undefined && panel.rank_reward_mc.icon != undefined &&
      panel.rank_reward_mc.icon.image == saved.image;
}

function LssNativeRewardVisibility()
{
   return {panel:heroes_mc.next_rank_mc,banner:heroes_mc.champbanner_mc,upgrade:heroes_mc.upgrade_btn,
      nextVisible:heroes_mc.next_rank_mc._visible,bannerVisible:heroes_mc.champbanner_mc._visible,
      upgradeVisible:heroes_mc.upgrade_btn._visible};
}

function LssRewardVisibilityControlsMatch(saved)
{
   return saved != undefined && heroes_mc.next_rank_mc == saved.panel &&
      heroes_mc.champbanner_mc == saved.banner && heroes_mc.upgrade_btn == saved.upgrade;
}

function LssAfterPrestigeVisibility()
{
   g_lssNativeRewardVisibility = LssNativeRewardVisibility();
   if(LssOwnsCompanionHero()) LssHideHostProfileControls();
   LssRenderNextWargear();
}

function LssRestoreRewardVisibility()
{
   var saved = g_lssNativeRewardVisibility;
   if(!LssRewardVisibilityControlsMatch(saved) || saved.applied == undefined) return;
   if(saved.panel._visible == saved.applied.next) saved.panel._visible = saved.nextVisible;
   if(saved.banner._visible == saved.applied.banner) saved.banner._visible = saved.bannerVisible;
   if(!saved.upgrade._visible) saved.upgrade._visible = saved.upgradeVisible;
   saved.applied = undefined;
}

function LssEmitRewardHover(current,target,rewardId,show)
{
   FEMovieLoader.ExecuteCallback(target,"OnLssNextWargearHover",
      [current.mode,current.owner,current.item,current.level,rewardId,show ? 1 : 0].join(";"));
}

function LssCloseRewardHover(current)
{
   var target = current.rewardHover;
   if(target == undefined) return;
   current.rewardHover = undefined;
   LssEmitRewardHover(current,target,current.reward.id,false);
}

function LssClearNextWargear(current)
{
   var saved = g_lssNativeNextWargear;
   var reward = current.reward;
   var wasDrawn = current.rewardDrawnOn == saved;
   var hover = current.rewardHover;
   current.rewardDrawnOn = undefined;
   current.rewardHover = undefined;
   current.reward = undefined;
   if(reward != undefined && wasDrawn && LssNextWargearControlsMatch(saved)) saved.image.loadMovie(saved.icon);
   if(hover != undefined) LssEmitRewardHover(current,hover,reward.id,false);
}

function LssRenderNextWargear()
{
   var current = g_lssHeroLevel;
   if(current == undefined || current.item !== g_lssNativeHeroItem || !heroes_mc._visible ||
      heroes_mc.next_rank_mc == undefined || heroes_mc.champbanner_mc == undefined ||
      heroes_mc.upgrade_btn == undefined) return false;

   var saved = g_lssNativeNextWargear;
   var reward = current.reward;
   var atCap = current.level + 1 == g_lssExperienceThresholds.length;
   var ready = !atCap && reward != undefined && LssNextWargearControlsMatch(saved);
   if(ready && current.rewardDrawnOn != saved)
   {
      saved.image.loadMovie(reward.icon);
      current.rewardDrawnOn = saved;
   }

   if(!LssRewardVisibilityControlsMatch(g_lssNativeRewardVisibility))
      g_lssNativeRewardVisibility = LssNativeRewardVisibility();
   var visibility = g_lssNativeRewardVisibility;
   visibility.panel._visible = ready;
   visibility.banner._visible = atCap;
   visibility.upgrade._visible = false;
   visibility.applied = {next:ready,banner:atCap};
   return ready;
}

function Receive_SetLssHeroNextWargear(mode,owner,item,level,heroBlueprint,rewardBlueprint,rewardId,icon)
{
   var current = g_lssHeroLevel;
   if(current == undefined || mode !== current.mode || owner !== current.owner || item !== current.item ||
      item !== g_lssNativeHeroItem ||
      level !== current.level || level + 1 >= g_lssExperienceThresholds.length || !heroes_mc._visible ||
      typeof(heroBlueprint) != "string" || typeof(rewardBlueprint) != "string" ||
      !LssHeroLevelInteger(rewardId) || rewardId <= 0 || rewardId > 4294967295 ||
      typeof(icon) != "string" || icon.length >= 1024) return false;

   var route = icon.split("\\").join("/").toLowerCase();
   var prefix = "img://data:ui/textures/";
   var authored = g_lssAuthoredRewardPaths[heroBlueprint.split("\\").join("/").toLowerCase()];
   if(route.indexOf(prefix) != 0 || route.length <= prefix.length || route.indexOf("..") >= 0 || authored == undefined ||
      authored[level] == "" || authored[level] != rewardBlueprint.split("\\").join("/").toLowerCase() ||
      !LssNextWargearControlsMatch(g_lssNativeNextWargear)) return false;

   var previous = current.reward;
   if(previous != undefined && previous.id == rewardId && previous.icon == icon) return LssRenderNextWargear();
   LssCloseRewardHover(current);
   if(g_lssHeroLevel !== current || current.level !== level || current.reward !== previous) return false;
   current.rewardDrawnOn = undefined;
   current.reward = {id:rewardId,icon:icon};
   return LssRenderNextWargear();
}

function LssRouteNextWargearHover(obj,show)
{
   var current = g_lssHeroLevel;
   if(current == undefined) return false;
   if(!show)
   {
      if(current.rewardHover == obj) LssCloseRewardHover(current);
      return true;
   }
   var saved = g_lssNativeNextWargear;
   if(current.rewardHover == undefined && current.reward != undefined && current.rewardDrawnOn == saved &&
      LssNextWargearControlsMatch(saved) && saved.panel._visible && obj == saved.panel.rank_reward_mc)
   {
      current.rewardHover = obj;
      LssEmitRewardHover(current,obj,current.reward.id,true);
   }
   return true;
}
