var g_lssFsHostInventory;
var g_lssFsRetiredHostInventoryOwner = 0;
var g_lssFsStockInventoryEnabled = false;
var g_lssFsStockHostInventory;
var g_lssFsHostInventoryRoot = this;
var g_lssFsHostInventoryCells = ["accessory_slot0_mc","accessory_slot1_mc","accessory_slot2_mc",
   "armor_slot_mc","commander_slot_mc","left_slot_mc","right_slot_mc"];
var g_lssFsHostGearEvents = ["onRollOver","onRollOut","onDragOver","onDragOut","onPress","onRelease","onReleaseOutside"];

function LssFsHostInventoryInteger(value, minimum, maximum)
{
   return typeof(value) == "number" && value >= minimum && value <= maximum && value == Math.floor(value);
}

function LssFsHostInventoryOwner(owner)
{
   var current = g_lssFsHostInventory;
   return current != undefined && current.owner === owner ? current : undefined;
}

function LssFsActiveHostInventoryView()
{
   var current = g_lssFsHostInventory;
   return current == undefined ? undefined : current.view;
}

function LssFsCancelHostInventoryDrag()
{
   var current = g_lssFsHostInventory;
   if(current == undefined || current.drag == undefined) return;
   current.drag.picture.removeMovieClip();
   current.drag = undefined;
}

function LssFsDrawHostInventoryEquipped(current, view)
{
   for(var cell = 0; cell < current.cells.length; cell++)
      if(current.cells[cell] != undefined)
         g_lssFsStockHostInventory.drawEquipped.call(g_lssFsHostInventoryRoot,
            view.equippedGear[cell],current.cells[cell].clip,false);

   var squad = g_lssFsHostInventoryRoot.squad_info;
   if(squad == undefined) return;
   if(current.weaponUi == undefined || current.weaponUi.squad !== squad)
   {
      LssFsRestoreHostWeaponUi(current);
      current.weaponUi = {
         squad:squad,
         socketRight:squad.socket_right_slot_mc._visible,
         twoHanded:squad.two_handed_txt._visible,
         left:squad.left_txt._visible,
         right:squad.right_txt._visible
      };
   }
   var twoHanded = view.twoHanded === true;
   var showOffhand = !twoHanded;
   if(current.cells[6] != undefined) current.cells[6].clip._visible = showOffhand;
   if(squad.socket_right_slot_mc != undefined) squad.socket_right_slot_mc._visible = showOffhand;
   if(squad.two_handed_txt != undefined) squad.two_handed_txt._visible = twoHanded;
   if(squad.left_txt != undefined) squad.left_txt._visible = showOffhand;
   if(squad.right_txt != undefined) squad.right_txt._visible = showOffhand;
}

function LssFsRestoreHostWeaponUi(current)
{
   var ui = current.weaponUi;
   if(ui == undefined) return;
   var squad = ui.squad;
   if(squad != undefined)
   {
      if(squad.socket_right_slot_mc != undefined) squad.socket_right_slot_mc._visible = ui.socketRight;
      if(squad.two_handed_txt != undefined) squad.two_handed_txt._visible = ui.twoHanded;
      if(squad.left_txt != undefined) squad.left_txt._visible = ui.left;
      if(squad.right_txt != undefined) squad.right_txt._visible = ui.right;
   }
   current.weaponUi = undefined;
}

function LssFsCreateHostInventoryList(current, view)
{
   var original = g_lssFsHostInventoryRoot.scrollbox;
   var previous = current.list;
   var name = previous != undefined && previous.pane._name == "lssfs_local_wargear" ?
      "lssfs_local_wargear_next" : "lssfs_local_wargear";
   var pane = original.duplicateMovieClip(name,g_lssFsHostInventoryRoot.getNextHighestDepth());
   if(pane == undefined) return false;
   var content = pane.content;
   var nativeContent = original.content;
   var groups = [
      {header:content.header_weapons,row:content.slot_weapons0,indices:[]},
      {header:content.header_armor,row:content.slot_armor0,indices:[]},
      {header:content.header_accessories,row:content.slot_accessories0,indices:[]},
      {header:content.header_commander,row:content.slot_commander0,indices:[]}
   ];
   for(var group = 0; group < groups.length; group++)
      if(groups[group].header == undefined || groups[group].row == undefined)
      {
         pane.removeMovieClip();
         return false;
      }
   for(var i = 0; i < view.inventory.length; i++)
   {
      var type = view.inventoryGear[i].m_Type;
      if(type == Wargear.Type.consumable) type = Wargear.Type.accessory;
      if(groups[type] != undefined) groups[type].indices.push(i);
   }

   var y = groups[0].header._y;
   view.inventoryClips = [];
   for(var group = 0; group < groups.length; group++)
   {
      var section = groups[group];
      var indices = section.indices;
      var rows = Math.ceil(indices.length / 4);
      section.header._visible = section.row._visible = rows > 0;
      if(rows == 0) continue;
      section.header.gotoAndStop(nativeContent[section.header._name]._currentframe);
      section.header.over._visible = section.header.down._visible = section.header.toggled_on._visible = false;
      section.header._y = y;
      y += 66;
      for(var number = 0; number < rows; number++)
      {
         var row = number == 0 ? section.row : section.row.duplicateMovieClip(
            "lssfs_" + group + "_row" + number,content.getNextHighestDepth());
         row._y = y;
         y += 89;
         for(var column = 0; column < 4; column++)
         {
            var slot = row["slot" + column];
            var index = indices[number * 4 + column];
            slot._visible = index != undefined;
            if(index == undefined) continue;
            slot.index = index;
            slot.up._visible = true;
            slot.over._visible = slot.down._visible = slot.locked._visible = false;
            slot.new_mc._visible = slot.cannot_equip_mc._visible = slot.disabled._visible = false;
            if(slot.count_txt != undefined) slot.count_txt._visible = false;
            loadMovie("img://" + view.inventoryGear[index].m_IconFilePath,slot.up.image);
            LssFsBindHostGearButtons(slot,current.actions);
            view.inventoryClips.push(slot);
         }
      }
   }
   y += 20;
   var scroll = new ScrollBox(pane.content_mask,content,pane.btn_up,pane.btn_down,pane.btn_thumb,
      pane.scroll_bar,pane.mouse_wheel_mask);
   scroll.SetSmallChange(scroll_box.m_SmallChange);
   scroll.SetLargeChange(scroll_box.m_LargeChange);
   scroll.OnContentChanged(y);
   var visible = original._visible;
   if(previous != undefined)
   {
      visible = previous.visible;
      if(scroll.GetContentRange() > 0) scroll.ScrollToPos(previous.scroll.GetScrollPos());
      Mouse.removeListener(previous.scroll);
      previous.pane.removeMovieClip();
   }
   else Mouse.removeListener(scroll_box);
   current.list = {pane:pane,scroll:scroll,original:original,visible:visible};
   pane._visible = true;
   original._visible = false;
   return true;
}

function LssFsForwardHostGearAction(slot, action)
{
   return function() { return action.apply(slot,arguments); };
}

function LssFsBindHostGearButtons(slot, actions)
{
   var hitArea = slot.hit_area_mc;
   for(var i = 0; i < actions.length; i++)
   {
      var event = g_lssFsHostGearEvents[i];
      slot[event] = actions[i];
      if(typeof(hitArea[event]) == "function")
         hitArea[event] = LssFsForwardHostGearAction(slot,actions[i]);
   }
}

function LssFsHideNativeEquipmentClip(clip)
{
   if(clip == undefined) return undefined;
   var state = {clip:clip,alpha:clip._alpha,enabled:clip.enabled,hitEnabled:clip.hit_area_mc.enabled};
   clip._alpha = 0;
   clip.enabled = false;
   if(clip.hit_area_mc != undefined) clip.hit_area_mc.enabled = false;
   return state;
}

function LssFsRestoreNativeEquipmentClip(state)
{
   if(state == undefined) return;
   state.clip._alpha = state.alpha;
   state.clip.enabled = state.enabled;
   if(state.clip.hit_area_mc != undefined) state.clip.hit_area_mc.enabled = state.hitEnabled;
}

function LssFsCreateHostEquipmentCell(current, cell)
{
   var squad = g_lssFsHostInventoryRoot.squad_info;
   var name = g_lssFsHostInventoryCells[cell];
   var original = squad[name];
   if(original == undefined) return false;
   var clip = original.duplicateMovieClip("lssfs_equipped_" + cell,squad.getNextHighestDepth());
   if(clip == undefined) return false;
   clip._alpha = 100;
   clip._visible = true;
   clip.index = cell;
   clip.enabled = true;
   clip.over._visible = clip.down._visible = false;
   clip.cannot_equip_mc._visible = false;
   clip.count_txt._visible = false;
   LssFsBindHostGearButtons(clip,current.actions);
   current.cells[cell] = {clip:clip,original:LssFsHideNativeEquipmentClip(original),
      defaultCell:LssFsHideNativeEquipmentClip(squad["default_" + name])};
   return true;
}

function LssFsRestoreHostEquipmentCells(current)
{
   for(var i = 0; i < current.cells.length; i++)
   {
      var cell = current.cells[i];
      if(cell == undefined) continue;
      cell.clip.removeMovieClip();
      LssFsRestoreNativeEquipmentClip(cell.original);
      LssFsRestoreNativeEquipmentClip(cell.defaultCell);
   }
}

function LssFsReadHostInventoryClipWidth(name)
{
   var stock = g_lssFsStockHostInventory;
   var width = stock.readClipWidth.call(this,name);
   if(name == "/squad_info/xp_bar/mask" && isFinite(width) && width > 0)
      stock.progressWidth = {bar:g_lssFsHostInventoryRoot.squad_info.xp_bar,width:width};
   return width;
}

function LssFsRestoreHostInventoryProgress(current)
{
   var display = current.progressBar;
   if(display == undefined) return;
   display.clip.removeMovieClip();
   if(display.stock._alpha == 0) display.stock._alpha = display.alpha;
   current.progressBar = undefined;
}

function LssFsDrawHostInventoryProgress(current)
{
   var progress = current.progress;
   var display = current.progressBar;
   var squad = g_lssFsHostInventoryRoot.squad_info;
   var stock = squad.xp_bar;
   if(progress == undefined || (display != undefined && display.stock !== stock))
   {
      LssFsRestoreHostInventoryProgress(current);
      display = undefined;
   }
   if(progress == undefined || stock == undefined) return;
   if(display == undefined)
   {
      // Leave the engine's labels and fill current on its own bar.
      var clip = stock.duplicateMovieClip("lssfs_local_xp_bar",squad.getNextHighestDepth());
      if(clip == undefined) return;
      clip.gotoAndStop(1);
      var measured = g_lssFsStockHostInventory.progressWidth;
      var width = measured != undefined && measured.bar === stock ? measured.width : clip.mask._width;
      if(clip.level_txt == undefined || clip.xp_txt == undefined || clip.mask == undefined ||
         clip.endcap == undefined || !isFinite(width) || width <= 0)
      {
         clip.removeMovieClip();
         return;
      }
      clip.tooltip_type = stock.tooltip_type;
      clip.tooltip_title = stock.tooltip_title;
      clip.tooltip_description = stock.tooltip_description;
      display = {clip:clip,stock:stock,alpha:stock._alpha,width:width};
      current.progressBar = display;
      stock._alpha = 0;
   }
   // The native progress control scales the mask width and moves the endcap to its edge.
   var fill = display.width * progress.full;
   display.clip.mask._width = fill;
   display.clip.endcap._x = fill;
   display.clip.level_txt.text = progress.level;
   display.clip.xp_txt.text = progress.experience;
}

function LssFsRetireHostInventory()
{
   var current = g_lssFsHostInventory;
   if(current != undefined) current.hoverCode = 0;
   LssFsCancelHostInventoryDrag();
   g_lssFsHostInventory = undefined;
   HideWargearTooltip();
   if(current == undefined) return;
   Mouse.removeListener(current.mouse);
   g_lssFsRetiredHostInventoryOwner = current.owner;
   LssFsRestoreHostWeaponUi(current);
   LssFsRestoreHostEquipmentCells(current);
   LssFsRestoreHostInventoryProgress(current);
   if(current.list != undefined)
   {
      Mouse.removeListener(current.list.scroll);
      current.list.pane.removeMovieClip();
      current.list.original._visible = current.list.visible;
      Mouse.addListener(scroll_box);
   }
}

function Receive_LssFsHostInventoryUseStock(enabled)
{
   if(enabled !== true && enabled !== false && enabled !== 0 && enabled !== 1) return false;
   var useStock = enabled === true || enabled === 1;
   if(useStock != g_lssFsStockInventoryEnabled)
   {
      LssFsRetireHostInventory();
      g_lssFsStockInventoryEnabled = useStock;
   }
   return true;
}

function Receive_LssFsHostInventoryBegin(owner, nativeTooltips)
{
   if(g_lssFsStockInventoryEnabled ||
      !LssFsHostInventoryInteger(owner,g_lssFsRetiredHostInventoryOwner + 1,4294967295) ||
      accept_btn.onRelease !== LssFsHostInventoryTerminalRelease) return false;
   var current = g_lssFsHostInventory;
   if(current != undefined && current.owner !== owner) return false;
   if(current == undefined)
   {
      _global.gfxExtensions = true;
      LssFsCancelHostInventoryDrag();
      HideWargearTooltip();
      var actions = [LssFsHostInventorySlotHover,LssFsHostInventorySlotRollOut,LssFsHostInventorySlotHover,
         LssFsHostInventorySlotRollOut,LssFsHostInventorySlotPress,LssFsFinishHostInventoryDrag,
         LssFsFinishHostInventoryDrag];
      var mouse = {onMouseDown:LssFsHostInventoryMouseDown,onMouseUp:LssFsHostInventoryMouseUp};
      current = {owner:owner,edits:[],cells:[],actions:actions,mouse:mouse,skipRightUp:false};
      g_lssFsHostInventory = current;
      Mouse.addListener(mouse);
   }
   current.nativeTooltips = nativeTooltips === true || nativeTooltips === 1;
   current.hoverCode = 0;
   current.staging = {byIndex:[],items:[]};
   return true;
}

function Receive_LssFsHostInventoryAdd(owner, blueprint, mask, type, slot, name, level, basic, icon, quality,
                                         defaultItem, positive, negative, requirement)
{
   var current = LssFsHostInventoryOwner(owner);
   if(current == undefined || current.staging == undefined ||
      !LssFsHostInventoryInteger(blueprint,0,268435454) || !LssFsHostInventoryInteger(mask,0,127) ||
      !LssFsHostInventoryInteger(type,Wargear.Type.weapon,Wargear.Type.expendable) ||
      !LssFsHostInventoryInteger(quality,Wargear.Quality.common,Wargear.Quality.legendary) ||
      typeof(name) != "string" || typeof(icon) != "string" ||
      (typeof(defaultItem) != "boolean" && defaultItem !== 0 && defaultItem !== 1) ||
      current.staging.byIndex[blueprint] != undefined) return false;

   var gear = new Wargear();
   gear.m_Name = name;
   gear.m_Type = type;
   gear.m_Slot = slot;
   gear.m_LevelText = typeof(level) == "string" ? level : "";
   gear.m_BasicText = typeof(basic) == "string" ? basic : "";
   gear.m_PositiveText = typeof(positive) == "string" ? positive : "";
   gear.m_NegativeText = typeof(negative) == "string" ? negative : "";
   gear.m_RequirementText = typeof(requirement) == "string" ? requirement : "";
   gear.m_IconFilePath = icon;
   gear.m_Quality = quality;
   gear.m_Count = -1;
   gear.m_IsNew = false;
   gear.m_IsDefault = defaultItem === true || defaultItem === 1;

   var item = {blueprint:blueprint,mask:mask,gear:gear};
   current.staging.byIndex[blueprint] = item;
   current.staging.items.push(item);
   return true;
}

function Receive_LssFsHostInventoryPresent(owner, accessory1, accessory2, accessory3, armor, commander, primary, offhand,
                                            level, experience, full, twoHanded, acceptedEdit)
{
   var current = LssFsHostInventoryOwner(owner);
   if(current == undefined || scroll_box == undefined || accept_btn.onRelease !== LssFsHostInventoryTerminalRelease)
      return 1;
   var catalogue = current.staging == undefined ? current.catalogue : current.staging;
   if(catalogue == undefined) return 2;

   var cells = [accessory1,accessory2,accessory3,armor,commander,primary,offhand];
   var view = {equipped:[],equippedGear:[],inventory:[],inventoryGear:[]};
   var equipped = [];
   for(var cell = 0; cell < cells.length; cell++)
   {
      if(cells[cell] === 0) continue;
      var item = catalogue.byIndex[cells[cell] - 1];
      if(item == undefined) return 2;
      view.equipped[cell] = item;
      view.equippedGear[cell] = item.gear;
      equipped[item.blueprint] = true;
   }
   view.twoHanded = twoHanded === true || twoHanded === 1;
   var prior = current.view;
   var inventoryChanged = prior == undefined;
   for(var i = 0; i < catalogue.items.length; i++)
   {
      var item = catalogue.items[i];
      // The native inventory layout has four groups and no row for expendables.
      if(item.mask == 0 || equipped[item.blueprint] || item.gear.m_Type == Wargear.Type.expendable) continue;
      if(!inventoryChanged && prior.inventory[view.inventory.length] !== item) inventoryChanged = true;
      view.inventory.push(item);
      view.inventoryGear.push(item.gear);
   }

   for(var cell = 0; cell < cells.length; cell++)
   {
      if(current.cells[cell] == undefined && !LssFsCreateHostEquipmentCell(current,cell)) return 3;
   }

   LssFsCancelHostInventoryDrag();
   HideWargearTooltip();
   if(inventoryChanged || view.inventory.length != prior.inventory.length)
   {
      if(!LssFsCreateHostInventoryList(current,view)) return 4;
   }
   else view.inventoryClips = prior.inventoryClips;
   current.catalogue = catalogue;
   current.staging = undefined;
   current.view = view;
   LssFsDrawHostInventoryEquipped(current,view);
   current.progress = typeof(level) == "string" && level.length > 0 &&
      typeof(experience) == "string" && experience.length > 0 && (full === 0 || full === 1) ?
      {level:level,experience:experience,full:full} : undefined;
   LssFsDrawHostInventoryProgress(current);
   current.hoverCode = 0;
   if(acceptedEdit > 0)
      FrontEndAudio.PlaySound(acceptedEdit >= 2147483648 ?
         FrontEndAudio.Sound.wargear_item_remove : FrontEndAudio.Sound.wargear_item_equip);
   return 0;
}

function Receive_LssFsHostInventoryEdit(owner)
{
   var current = LssFsHostInventoryOwner(owner);
   if(current != undefined && current.progress != undefined && current.progressBar == undefined)
      LssFsDrawHostInventoryProgress(current);
   return current != undefined && current.edits.length > 0 ? current.edits.shift() : 0;
}

function Receive_LssFsHostInventoryHover(owner)
{
   var current = LssFsHostInventoryOwner(owner);
   return current != undefined && current.hoverCode != undefined ? current.hoverCode : 0;
}

function Receive_LssFsHostInventoryEnd(owner)
{
   if(LssFsHostInventoryOwner(owner) == undefined) return false;
   LssFsRetireHostInventory();
   return true;
}

function LssFsIsHostEquipmentCell(current, clip)
{
   var cell = current.cells[clip.index];
   return cell != undefined && cell.clip === clip;
}

function LssFsHostInventorySlotHover()
{
   var current = g_lssFsHostInventory;
   var view = LssFsActiveHostInventoryView();
   if(view == undefined || !IsSlotClickable(this)) return;
   var equipped = LssFsIsHostEquipmentCell(current,this);
   var item = equipped ? view.equipped[this.index] : view.inventory[this.index];
   if(item == undefined) return;

   HideWargearTooltip();
   this.over._visible = true;
   FrontEndAudio.PlaySound(FrontEndAudio.Sound.mouse_rollover);
   if(current.nativeTooltips)
   {
      current.hoverCode = equipped ? (268435456 + this.index * 1048576 + item.blueprint + 1) :
         (536870912 + item.mask * 1048576 + item.blueprint + 1);
      return;
   }
   ShowWargearTooltip(this,item.gear,0);
   if(equipped) return;
   for(var cell = 0; cell < current.cells.length; cell++)
      if((item.mask & (1 << cell)) && view.equippedGear[cell] != undefined)
         ShowWargearTooltip(this,view.equippedGear[cell],1);
}

function LssFsHostInventorySlotRollOut()
{
   this.over._visible = false;
   HideWargearTooltip();
   if(g_lssFsHostInventory != undefined) g_lssFsHostInventory.hoverCode = 0;
}

function LssFsHostInventorySlotPress()
{
   var current = g_lssFsHostInventory;
   var view = LssFsActiveHostInventoryView();
   if(view == undefined || current.drag != undefined || !IsSlotClickable(this)) return;
   var equipped = LssFsIsHostEquipmentCell(current,this);
   var item = equipped ? view.equipped[this.index] : view.inventory[this.index];
   if(item == undefined || (equipped && item.gear.m_IsDefault)) return;

   FrontEndAudio.PlaySound(FrontEndAudio.Sound.button_click);
   var root = g_lssFsHostInventoryRoot;
   var picture = root.createEmptyMovieClip("lssfs_gear_drag",root.getNextHighestDepth());
   var image = picture.createEmptyMovieClip("image",0);
   image._x = image._y = -k_IconSize / 2;
   loadMovie("img://" + item.gear.m_IconFilePath,image);
   picture.onEnterFrame = function()
   {
      this._x = this._parent._xmouse;
      this._y = this._parent._ymouse;
   };
   picture.onEnterFrame();
   current.drag = {slot:this,equipped:equipped,item:item,picture:picture};
   HideWargearTooltip();
   current.hoverCode = 0;
}

function LssFsHostInventoryPointer()
{
   var root = g_lssFsHostInventoryRoot;
   var point = {x:root._xmouse,y:root._ymouse};
   root.localToGlobal(point);
   return point;
}

function LssFsHitHostGearSlot(clip, point)
{
   if(!clip._visible) return false;
   // The slot art can extend beyond the native icon square.
   var local = {x:point.x,y:point.y};
   clip.globalToLocal(local);
   return local.x >= 0 && local.y >= 0 && local.x < k_IconSize && local.y < k_IconSize;
}

function LssFsHostInventoryEquippedAtMouse(current, point)
{
   for(var cell = 0; cell < current.cells.length; cell++)
   {
      var clip = current.cells[cell].clip;
      if(LssFsHitHostGearSlot(clip,point)) return cell;
   }
   return -1;
}

function LssFsHostInventoryListAtMouse(current, point)
{
   if(current.list == undefined || !current.list.pane.content_mask.hitTest(point.x,point.y,false)) return undefined;
   var slots = current.view.inventoryClips;
   for(var i = 0; i < slots.length; i++)
      if(LssFsHitHostGearSlot(slots[i],point)) return slots[i];
   return undefined;
}

function LssFsQueueHostInventoryEquip(current, item, cell)
{
   if(item != undefined && (cell == 7 || (item.mask & (1 << cell))))
      current.edits.push(1 + item.blueprint * 8 + cell);
}

function LssFsHostInventoryDropCell(item, cell)
{
   if(item == undefined) return -1;
   // Stock weapon drops on either weapon socket use the same equip route
   // as right-click, which resolves handedness and restores defaults.
   if((cell == 5 || cell == 6) && item.gear.m_Type == Wargear.Type.weapon) return 7;
   return (item.mask & (1 << cell)) ? cell : -1;
}

function LssFsHostInventoryMouseDown(button)
{
   var current = g_lssFsHostInventory;
   if(current == undefined || button != 2) return;
   if(current.drag != undefined)
   {
      LssFsCancelHostInventoryDrag();
      current.skipRightUp = true;
   }
}

function LssFsHostInventoryMouseUp(button)
{
   var current = g_lssFsHostInventory;
   if(current == undefined) return;
   if(button == 2)
   {
      if(current.skipRightUp)
      {
         current.skipRightUp = false;
         return;
      }
      if(current.drag == undefined) LssFsHostInventoryRightClick();
      return;
   }
   LssFsFinishHostInventoryDrag();
}

function LssFsHostInventoryRightClick()
{
   if(g_lssFsStockInventoryEnabled) return g_lssFsStockHostInventory.rightClick.apply(this,arguments);
   var current = g_lssFsHostInventory;
   var view = LssFsActiveHostInventoryView();
   if(view == undefined) return true;

   var point = LssFsHostInventoryPointer();
   var cell = LssFsHostInventoryEquippedAtMouse(current,point);
   if(cell >= 0)
   {
      var item = view.equipped[cell];
      if(item != undefined && !item.gear.m_IsDefault)
         current.edits.push(2147483648 + cell);
      return true;
   }
   var clip = LssFsHostInventoryListAtMouse(current,point);
   if(clip == undefined) return false;
   if(IsSlotClickable(clip))
   {
      var item = view.inventory[clip.index];
      if(item != undefined && item.mask != 0)
         LssFsQueueHostInventoryEquip(current,item,7);
   }
   return true;
}

function LssFsFinishHostInventoryDrag()
{
   var current = g_lssFsHostInventory;
   var view = LssFsActiveHostInventoryView();
   if(view == undefined || current.drag == undefined) return;
   var point = LssFsHostInventoryPointer();
   if(LssFsHitHostGearSlot(current.drag.slot,point))
   {
      LssFsCancelHostInventoryDrag();
      return;
   }
   if(current.drag.equipped)
   {
      var clip = LssFsHostInventoryListAtMouse(current,point);
      var replacement = clip != undefined && IsSlotClickable(clip) ? view.inventory[clip.index] : undefined;
      var cell = current.drag.slot.index;
      var dropCell = LssFsHostInventoryDropCell(replacement,cell);
      if(dropCell >= 0)
         LssFsQueueHostInventoryEquip(current,replacement,dropCell);
      else if(clip != undefined || (trash_mc._visible && trash_mc.hitTest(point.x,point.y,false)))
         current.edits.push(2147483648 + cell);
   }
   else
   {
      var cell = LssFsHostInventoryEquippedAtMouse(current,point);
      var dropCell = cell >= 0 ? LssFsHostInventoryDropCell(current.drag.item,cell) :
         (bg3d.hitTest(point.x,point.y,false) ? 7 : -1);
      if(dropCell >= 0)
         LssFsQueueHostInventoryEquip(current,current.drag.item,dropCell);
   }
   LssFsCancelHostInventoryDrag();
}

function LssFsHostInventoryTerminalRelease()
{
   if(!g_lssFsStockInventoryEnabled && (this === accept_btn || this === back_btn))
   {
      LssFsCancelHostInventoryDrag();
      if(this === accept_btn && LssFsActiveHostInventoryView() == undefined) return;
   }
   return g_lssFsStockHostInventory.release.apply(this,arguments);
}

function LssFsBindHostInventory()
{
   var stock = {drawEquipped:UpdateEquippedWargear,rightClick:OnRightClick,release:Send_OnRelease,
      readClipWidth:Receive_GetMovieClipWidth};
   g_lssFsStockHostInventory = stock;
   OnRightClick = LssFsHostInventoryRightClick;
   Send_OnRelease = LssFsHostInventoryTerminalRelease;
   Receive_GetMovieClipWidth = LssFsReadHostInventoryClipWidth;

   if(accept_btn.onRelease === stock.release) accept_btn.onRelease = Send_OnRelease;
   if(back_btn.onRelease === stock.release) back_btn.onRelease = Send_OnRelease;
}

LssFsBindHostInventory();
