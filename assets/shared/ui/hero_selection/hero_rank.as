var g_lssNativeHeroRank;

function LssHeroRankSnapshot()
{
   var clip = heroes_mc == undefined ? undefined : heroes_mc.current_rank_img_mc;
   if(clip == undefined) return undefined;
   if(g_lssNativeHeroRank == undefined || g_lssNativeHeroRank.clip !== clip)
      g_lssNativeHeroRank = {clip:clip,visible:clip._visible,appliedHost:false};
   return g_lssNativeHeroRank;
}

function LssCaptureNativeHeroRank(nativeArgs)
{
   var saved = LssHeroRankSnapshot();
   if(saved == undefined) return;
   // Native PopulateHeroInfo refreshed the textures and timeline, while the
   // actor's visibility override can still be in force on the same clip.
   if(saved.appliedVisible === undefined || saved.clip._visible !== saved.appliedVisible)
      saved.visible = saved.clip._visible;
   saved.appliedArt = undefined;
   saved.appliedHost = false;
   saved.frame = undefined;
   var elite = Number(nativeArgs[16]);
   if(typeof(nativeArgs[14]) != "string" || typeof(nativeArgs[15]) != "string" ||
      !LssHeroLevelInteger(elite) || elite < 0 ||
      saved.clip.gem_mc == undefined || saved.clip.gem_mc.image == undefined ||
      saved.clip.badge_mc == undefined || saved.clip.badge_mc.image == undefined) return;
   saved.gemImage = saved.clip.gem_mc.image;
   saved.badgeImage = saved.clip.badge_mc.image;
   saved.gem = nativeArgs[14];
   saved.badge = nativeArgs[15];
   saved.frame = "elite" + String(elite);
}

function LssRestoreHeroRankArt()
{
   var saved = g_lssNativeHeroRank;
   if(saved == undefined || heroes_mc == undefined || heroes_mc.current_rank_img_mc !== saved.clip) return;
   if(saved.appliedArt != undefined && LssNativeRankArtControlsMatch(saved))
   {
      saved.gemImage.loadMovie(saved.gem);
      saved.badgeImage.loadMovie(saved.badge);
      if(!saved.appliedHost) saved.clip.gotoAndStop(saved.frame);
   }
   if(saved.appliedVisible !== undefined && saved.clip._visible === saved.appliedVisible)
      saved.clip._visible = saved.visible;
   saved.appliedArt = undefined;
   saved.appliedVisible = undefined;
   saved.appliedHost = false;
}

function LssRenderHeroRankArt()
{
   var owned = LssOwnsCompanionHero();
   var saved = LssHeroRankSnapshot();
   if(saved == undefined) return;

   var current = g_lssHeroLevel;
   var art = current != undefined &&
      (!owned || (current.mode === 2 && current.owner === g_lssCompanionHeroOwner)) &&
      current.item === g_lssNativeHeroItem && current.rankArt != undefined ?
      current.rankArt[current.level - 1] : undefined;
   if(!owned)
   {
      if(art != undefined && saved.gem != undefined && LssNativeRankArtControlsMatch(saved))
      {
         if(saved.appliedArt !== art)
         {
            saved.gemImage.loadMovie(art[0]);
            saved.badgeImage.loadMovie(art[1]);
            saved.appliedArt = art;
            saved.appliedHost = true;
         }
      }
      else if(saved.appliedHost)
      {
         LssRestoreHeroRankArt();
      }
      return;
   }
   var ready = art != undefined && saved.frame != undefined && LssNativeRankArtControlsMatch(saved);
   if(ready && saved.appliedArt !== art)
   {
      saved.gemImage.loadMovie(art[0]);
      saved.badgeImage.loadMovie(art[1]);
      saved.clip.gotoAndStop("elite0");
      saved.appliedArt = art;
      saved.appliedHost = false;
   }
   saved.clip._visible = ready;
   saved.appliedVisible = ready;
}
