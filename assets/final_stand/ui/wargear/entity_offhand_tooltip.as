function Receive_LssFsAddEntityOffhand(owner, blueprint, type, slot, title, description, icon, quality)
{
   if(typeof(title) != "string" || !title.length || typeof(description) != "string" || !description.length ||
      !Receive_LssFsHostInventoryAdd(owner,blueprint,0,type,slot,title,"",description,icon,quality,true))
      return false;
   var current = LssFsHostInventoryOwner(owner);
   current.entityOffhand = current.staging.byIndex[blueprint];
   return true;
}

function LssFsBindEntityOffhandHint(clip, gear)
{
   if(clip == undefined) return;
   if(gear != undefined)
   {
      if(clip.lssFsEntityHint == undefined)
         clip.lssFsEntityHint = {type:clip.tooltip_type,title:clip.tooltip_title,description:clip.tooltip_description};
      clip.tooltip_type = TooltipType.TypeGeneric;
      clip.tooltip_title = gear.m_Name;
      clip.tooltip_description = gear.m_BasicText;
   }
   else if(clip.lssFsEntityHint != undefined)
   {
      clip.tooltip_type = clip.lssFsEntityHint.type;
      clip.tooltip_title = clip.lssFsEntityHint.title;
      clip.tooltip_description = clip.lssFsEntityHint.description;
      delete clip.lssFsEntityHint;
   }
}

var g_lssFsPresentInventoryGear = Receive_LssFsHostInventoryPresent;
function LssFsPresentInventoryEntityOffhand()
{
   var result = g_lssFsPresentInventoryGear.apply(this,arguments);
   var current = LssFsHostInventoryOwner(arguments[0]);
   if(result === 0 && current != undefined && current.entityOffhand != undefined)
   {
      var clip = current.cells[6].clip;
      var gear = current.view.equipped[6] === current.entityOffhand && clip._visible ?
         current.entityOffhand.gear : undefined;
      LssFsBindEntityOffhandHint(clip,gear);
      LssFsBindEntityOffhandHint(clip.hit_area_mc,gear);
   }
   return result;
}
Receive_LssFsHostInventoryPresent = LssFsPresentInventoryEntityOffhand;

function Receive_LssFsEntityOffhandTooltip(owner, hoverCode)
{
   var current = LssFsHostInventoryOwner(owner);
   if(current == undefined || current.view == undefined || hoverCode !== current.hoverCode ||
      (hoverCode & 4026531840) != 536870912 || ((hoverCode >> 20) & 64) == 0) return false;
   var item = current.entityOffhand;
   var cell = current.cells[6];
   if(item == undefined || current.view.equipped[6] !== item || cell == undefined || !cell.clip._visible)
      return false;
   HideWargearTooltip();
   ShowWargearTooltip(cell.clip,item.gear,1);
   return true;
}
