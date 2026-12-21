function LssNativeRankArtControlsMatch(saved)
{
   return saved != undefined && heroes_mc != undefined && heroes_mc.current_rank_img_mc == saved.clip &&
          saved.clip.gem_mc != undefined && saved.clip.gem_mc.image == saved.gemImage &&
          saved.clip.badge_mc != undefined && saved.clip.badge_mc.image == saved.badgeImage;
}

function LssFormatExperienceCaption(nativeExperience, currentXP, requiredXP)
{
   if(nativeExperience == undefined) return undefined;
   var caption = nativeExperience.caption;
   var nativeCurrent = nativeExperience.current;
   var nativeRequired = nativeExperience.required;
   if(nativeCurrent.length == 0 || nativeRequired.length == 0) return undefined;
   var first = caption.indexOf(nativeCurrent);
   var second = caption.indexOf(nativeRequired,first + nativeCurrent.length);
   if(first < 0 || second < first + nativeCurrent.length) return undefined;
   // Keep the native localized prefix, separator and suffix. Unknown templates refuse.
   return caption.substring(0,first) + String(currentXP) +
          caption.substring(first + nativeCurrent.length,second) + String(requiredXP) +
          caption.substring(second + nativeRequired.length);
}

function LssApplyExperienceFields(xp,nativeExperience)
{
   var caption = LssFormatExperienceCaption(nativeExperience,xp.current,xp.required);
   if(caption == undefined) return false;
   if(heroes_mc == undefined || heroes_mc.xp_bar_mc == undefined ||
      heroes_mc.xp_bar_mc.xp_txt == undefined || heroes_mc.xp_bar_mc.mask == undefined ||
      heroes_mc.xp_bar_mc.bar == undefined) return false;
   heroes_mc.xp_bar_mc.xp_txt.text = caption;
   // This is the stock Receive_PopulateHeroInfo progress formula.
   var progress = xp.required - xp.previous == 0 ? 1 :
                  (xp.current - xp.previous) / (xp.required - xp.previous);
   heroes_mc.xp_bar_mc.mask._width = heroes_mc.xp_bar_mc.bar._width * progress;
   return true;
}

// The pinned one-frame hero timeline places the native selector at SWF depth
// 133 and rank text at 132; depth 131 is empty. Only our clip is moved there.
function LssAiLevelLayerDepth(clip)
{
   if(heroes_mc == undefined || heroes_mc.hero_dropdown_mc == undefined ||
      heroes_mc.hero_dropdown_mc._parent != heroes_mc || heroes_mc.rank_txt == undefined ||
      clip == undefined || clip._parent != heroes_mc || heroes_mc[clip._name] != clip ||
      typeof(heroes_mc.hero_dropdown_mc.getDepth) != "function" ||
      typeof(heroes_mc.rank_txt.getDepth) != "function" || typeof(clip.getDepth) != "function" ||
      typeof(clip.swapDepths) != "function" || typeof(heroes_mc.getInstanceAtDepth) != "function")
      return undefined;
   // AVM1 exposes SWF timeline depths minus 16384. Refuse a changed timeline.
   if(heroes_mc.hero_dropdown_mc.getDepth() != -16251 || heroes_mc.rank_txt.getDepth() != -16252)
      return undefined;
   return -16253;
}

function LssAiLevelLayerMatches(clip)
{
   var depth = LssAiLevelLayerDepth(clip);
   return depth != undefined && clip.getDepth() == depth && heroes_mc.getInstanceAtDepth(depth) == clip;
}

function LssAiPlaceLevelBelowHero(clip)
{
   var depth = LssAiLevelLayerDepth(clip);
   if(depth == undefined) return false;
   if(LssAiLevelLayerMatches(clip)) return true;
   if(heroes_mc.getInstanceAtDepth(depth) != undefined) return false;
   clip.swapDepths(depth);
   return LssAiLevelLayerMatches(clip);
}

var g_lssAiLevelTypography;

function LssAiDefaultLevelTypography()
{
   return {size:1600 / 70,ls:100 / 70,selY:67 / 5,popY:3};
}

function LssAiLevelCaptionState(button)
{
   if(button == undefined) return undefined;
   if(button.up != undefined && button.up.caption != undefined) return button.up.caption;
   return button.caption;
}

function LssAiChooseLevelTypography(dropdown)
{
   var tiers = [
      LssAiDefaultLevelTypography(),
      {size:1600 / 70,ls:0,selY:67 / 5,popY:3},
      {size:1500 / 70,ls:0,selY:14,popY:7 / 2},
      {size:1400 / 70,ls:0,selY:74 / 5,popY:21 / 5},
      {size:1300 / 70,ls:0,selY:31 / 2,popY:5}
   ];
   if(dropdown == undefined || dropdown.m_listBox == undefined ||
      typeof(dropdown.GetItemCount) != "function")
      return tiers[0];
   var count = dropdown.GetItemCount();
   var maxUsable = 114;
   var maxW = 0;
   var maxLen = 0;
   var widestCap;
   for(var i = 0; i < count; i++)
   {
      var item = dropdown.m_listBox.GetItem(i);
      var btn = item == undefined || item.btn == undefined ? undefined : item.btn.GetButtonMovieClip();
      var cap = LssAiLevelCaptionState(btn);
      if(cap == undefined) continue;
      var txt = cap.text == undefined ? "" : String(cap.text);
      if(txt.length > maxLen) maxLen = txt.length;
      cap._xscale = 100;
      cap._yscale = 100;
      cap._width = 400;
      var fmt = cap.getTextFormat();
      fmt.size = tiers[0].size;
      fmt.letterSpacing = tiers[0].ls;
      fmt.align = "left";
      cap.setTextFormat(fmt);
      var tw = cap.textWidth;
      if(typeof(tw) == "number" && !isNaN(tw) && tw > maxW)
      {
         maxW = tw;
         widestCap = cap;
      }
   }
   if(maxW <= 0 || widestCap == undefined)
   {
      if(maxLen <= 8) return tiers[0];
      if(maxLen == 9) return tiers[1];
      return tiers[2];
   }
   if(maxW <= maxUsable) return tiers[0];
   for(var t = 1; t < tiers.length - 1; t++)
   {
      var wfmt = widestCap.getTextFormat();
      wfmt.size = tiers[t].size;
      wfmt.letterSpacing = tiers[t].ls;
      wfmt.align = "left";
      widestCap.setTextFormat(wfmt);
      var mw = widestCap.textWidth;
      if(typeof(mw) == "number" && !isNaN(mw) && mw <= maxUsable) return tiers[t];
   }
   return tiers[tiers.length - 1];
}

function LssAiStyleLevelButton(button, selected)
{
   if(button == undefined) return;
   var typo = g_lssAiLevelTypography != undefined ? g_lssAiLevelTypography : LssAiDefaultLevelTypography();
   var states = [button,button.up,button.over,button.down,button.toggled_on,button.disabled];
   for(var i = 0; i < states.length; i++)
   {
      var caption = states[i] == undefined ? undefined : states[i].caption;
      if(caption == undefined) continue;
      if(selected && caption._lssAiLevelOriginX == undefined)
         caption._lssAiLevelOriginX = caption._x;
      caption._xscale = 100;
      caption._width = 120;
      caption._height = 44;
      caption._yscale = 100;
      caption._y = selected ? typo.selY : typo.popY;
      caption._xscale = selected ? 7000 / 29 : 100;
      if(selected) caption._x = caption._lssAiLevelOriginX * 70 / 29;
      var format = caption.getTextFormat();
      format.size = typo.size;
      format.letterSpacing = typo.ls;
      format.align = "left";
      caption.setTextFormat(format);
      if(typeof(caption.setNewTextFormat) == "function")
         caption.setNewTextFormat(format);
   }
}

function LssAiStyleLevelDropdown()
{
   var clip = g_lssAiLevelDropdown.GetMC();
   var banner = heroes_mc.champbanner_mc;
   if(clip == undefined || banner == undefined || typeof(banner.getBounds) != "function") return false;
   clip._xscale = 70;
   clip._yscale = 70;
   var parts = [clip.background_mc,clip.dropdown_button_mc,clip.selected_item_mc];
   for(var i = 0; i < parts.length; i++)
   {
      parts[i]._xscale = 2900 / 70;
      parts[i]._yscale = 100;
   }
   clip.dropdown_button_mc._x = 35626 / 350;
   g_lssAiLevelTypography = LssAiChooseLevelTypography(g_lssAiLevelDropdown);
   LssAiStyleLevelButton(clip.selected_item_mc,true);
   i = 0;
   var nextRowY = 0;
   while(i < g_lssAiLevelDropdown.GetItemCount())
   {
      var item = g_lssAiLevelDropdown.m_listBox.GetItem(i);
      if(item == undefined || item.btn == undefined || item.mc == undefined) return false;
      LssAiStyleLevelButton(item.btn.GetButtonMovieClip(),false);
      item.mc._y = nextRowY;
      nextRowY += item.mc._height;
      i++;
   }
   var scrollBox = g_lssAiLevelDropdown.m_scrollBox;
   if(scrollBox == undefined || typeof(scrollBox.OnContentChanged) != "function") return false;
   // Recompute native range after the first styled reflow; later presentation updates
   // must not reset an open list's current scroll position.
   if(!g_lssAiLevelLayoutReady) scrollBox.OnContentChanged();
   var popup = clip.dropdown_list_mc;
   var popupBounds = popup.getBounds(clip);
   popup._x += 12496 / 70 - popupBounds.xMax;
   var bounds = clip.background_mc.getBounds(heroes_mc);
   var bannerBounds = banner.getBounds(heroes_mc);
   if(isNaN(bounds.xMin) || isNaN(bounds.xMax) || isNaN(bounds.yMin) || isNaN(bounds.yMax) ||
      isNaN(bannerBounds.xMin) || isNaN(bannerBounds.xMax) ||
      isNaN(bannerBounds.yMin) || isNaN(bannerBounds.yMax) ||
      bounds.xMax <= bounds.xMin || bounds.yMax <= bounds.yMin || bannerBounds.xMax <= bannerBounds.xMin ||
      bannerBounds.yMax <= bannerBounds.yMin) return false;
   // The native 584x248 banner art has its gold rail opening at x=242, y=52..100.
   var railLeft = bannerBounds.xMin + (bannerBounds.xMax - bannerBounds.xMin) * 242 / 584;
   var railTop = bannerBounds.yMin + (bannerBounds.yMax - bannerBounds.yMin) * 52 / 248;
   var railBottom = bannerBounds.yMin + (bannerBounds.yMax - bannerBounds.yMin) * 100 / 248;
   // The 484x60 background bitmap's visible border occupies x=2..479, y=1..57.
   var visibleLeft = bounds.xMin + (bounds.xMax - bounds.xMin) * 2 / 484;
   var visibleTop = bounds.yMin + (bounds.yMax - bounds.yMin) / 60;
   var visibleBottom = bounds.yMin + (bounds.yMax - bounds.yMin) * 58 / 60;
   var inset = (railBottom - railTop - (visibleBottom - visibleTop)) / 2;
   if(isNaN(inset) || inset < 0) return false;
   clip._x += railLeft + inset - visibleLeft;
   clip._y += railTop + inset - visibleTop;
   return true;
}
