"""在托管 Unreal Editor 的 Python 环境中导入 HUD 切图、发布纯表现 WBP。

在 Unreal Python 控制台执行本文件前，通过环境变量 CASTLE_GAMEPLAY_HUD_ART
设置同时包含 Hachimis_Gameplay_HUD_Progress 和 Hachimis_Monster_Progress_UI 的目录。
也可以用 runpy.run_path 后调用 publish(目录)。不会保存地图或其他已修改资产。
"""

import json
import os
import struct
from pathlib import Path

import unreal as ue


UI = "/Game/MovingCastle/UI"
KIT = f"{UI}/HUDKit"
FONT = "/Game/MovingCastle/Fonts/MicrosoftYaHei_Font"
BADGE = f"{UI}/Textures/T_UI_BadgeSlot"
def srgb(red, green, blue):
    """设计稿给出的 sRGB 色值转换为 Slate 使用的线性色。"""
    return ue.LinearColor(*(((value / 255 + .055) / 1.055) ** 2.4 for value in (red, green, blue)), 1)


WARM = srgb(248, 237, 212)
MUTED = srgb(185, 198, 186)
GOLD = srgb(236, 197, 130)
DARK = srgb(51, 49, 40)
WHITE = ue.LinearColor(1, 1, 1, 1)
PASS = ue.SlateVisibility.HIT_TEST_INVISIBLE
CHILDREN = ue.SlateVisibility.SELF_HIT_TEST_INVISIBLE
FRAMES = ("Card_Red", "Card_Yellow", "Card_Blue", "Card_Green")
THUMBS = ("Thumb_Room", "Thumb_Archer", "Thumb_Cannon", "Thumb_Farm",
          "Thumb_Balloon", "Thumb_Hive", "Thumb_Shield")
STATES = ("Button_Normal", "Button_Hover", "Button_Pressed", "Button_Active", "Button_Disabled")
PRIMARY = ("Button_Primary", "Button_PrimaryHover", "Button_PrimaryPressed", *STATES[3:])
MONSTER = {
    "Monster_Panel": (160, 80, 16),
    "Monster_IconPlate": (48, 48, 0),
    "Monster_Skull": (32, 32, 0),
    "Monster_Track": (160, 20, 6),
    "Monster_Fill": (160, 15, 6),
}


def require(value, message):
    if not value:
        raise RuntimeError(message)
    return value


def vector(x, y):
    return ue.Vector2D(x, y)


def import_kit(art_directory):
    """先检查所有文件名和 PNG 尺寸，再导入。素材不完整时不生成替代资源。"""
    base = Path(art_directory)
    kit = base / "Hachimis_Gameplay_HUD_Progress"
    monsters = base / "Hachimis_Monster_Progress_UI"
    with (kit / "assets/manifest.json").open("r", encoding="utf-8") as source:
        manifest = json.load(source)
    require(manifest["pngScale"] == 2 and len(manifest["parts"]) == 51, "HUD 素材清单需要 51 张 @2x 切图")
    layouts = json.loads((kit / "layout.json").read_text(encoding="utf-8"))["modes"]
    parts = {name: (info["width"], info["height"], info.get("slice", 0))
             for name, info in manifest["parts"].items()}
    directories = [(kit / "assets/png", parts), (monsters / "assets/png", MONSTER)]
    tasks = []
    for directory, source_parts in directories:
        require({path.stem for path in directory.glob("*.png")} == set(source_parts),
                f"{directory} 的 PNG 项目与清单不符")
        for name, (width, height, _) in source_parts.items():
            path = directory / f"{name}.png"
            with path.open("rb") as image:
                header = image.read(24)
            require(header[:8] == b"\x89PNG\r\n\x1a\n" and struct.unpack(">II", header[16:24]) == (width * 2, height * 2),
                    f"{path} 的 @2x 尺寸无效")
            task = ue.AssetImportTask()
            task.filename = str(path)
            task.destination_path = KIT
            task.destination_name = name
            task.automated = True
            task.replace_existing = True
            task.save = False
            tasks.append(task)
    ue.AssetToolsHelpers.get_asset_tools().import_asset_tasks(tasks)
    textures = {}
    for task in tasks:
        name = task.destination_name
        texture = require(ue.load_asset(f"{KIT}/{name}"), f"{name} 导入失败")
        require(isinstance(texture, ue.Texture2D), f"{name} 必须为 Texture2D")
        texture.set_editor_property("lod_group", ue.TextureGroup.TEXTUREGROUP_UI)
        texture.set_editor_property("compression_settings", ue.TextureCompressionSettings.TC_EDITOR_ICON)
        texture.set_editor_property("srgb", True)
        texture.set_editor_property("mip_gen_settings", ue.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        texture.set_editor_property("never_stream", True)
        require(ue.EditorAssetLibrary.save_loaded_asset(texture, False), f"{name} 保存失败")
        textures[name] = texture
    return textures, {**parts, **MONSTER}, layouts


class Designer:
    """只在 Editor 设计器写入控件、笔刷、字体与锚点，运行中的 HUD 由 C++ 驱动。"""

    def __init__(self, textures, parts):
        self.textures = textures
        self.parts = parts
        self.font = require(ue.load_asset(FONT), f"缺少字体 {FONT}")
        self.library = ue.CastleShopWBPBuilderLibrary
        self.blueprint = None

    def begin(self, path, native_parent=None):
        package = f"{UI}/{path}"
        if ue.EditorAssetLibrary.does_asset_exist(package):
            self.blueprint = require(ue.load_asset(package), f"无法加载 {package}")
        else:
            folder, name = package.rsplit("/", 1)
            factory = ue.WidgetBlueprintFactory()
            factory.set_editor_property("parent_class", require(native_parent, f"{package} 缺少 C++ 父类"))
            self.blueprint = require(ue.AssetToolsHelpers.get_asset_tools().create_asset(
                name, folder, ue.WidgetBlueprint, factory), f"无法创建 {package}")
        require(self.library.reset_widget_tree(self.blueprint), f"{package} 清空控件树失败")

    def finish(self):
        path = self.blueprint.get_path_name()
        require(self.library.compile_widget_blueprint_asset(self.blueprint), f"{path} 编译失败")
        require(ue.EditorAssetLibrary.save_loaded_asset(self.blueprint, False), f"{path} 保存失败")
        return require(self.blueprint.generated_class(), f"{path} 缺少生成类")

    def add(self, kind, name, parent=None, bounds=None, *, anchor=(0, 0), align=(0, 0), visibility=PASS):
        # Canvas 保持逻辑像素尺寸，适配让引擎视口 DPI 曲线统一完成。
        widget_class = kind.static_class() if isinstance(kind, type) else kind
        widget = require(self.library.construct_and_attach_widget(
            self.blueprint, widget_class, name, parent, True), f"{self.blueprint.get_name()} 无法添加 {name}")
        widget.set_visibility(visibility)
        if bounds is not None:
            x, y, width, height = bounds
            slot = widget.slot
            slot.set_anchors(ue.Anchors(vector(*anchor), vector(*anchor)))
            slot.set_alignment(vector(*align))
            slot.set_position(vector(x, y))
            slot.set_size(vector(width, height))
        return widget

    def image(self, name, texture, parent, bounds=None, **kwargs):
        widget = self.add(ue.Image, name, parent, bounds, **kwargs)
        width, height, slice_size = self.parts[texture]
        margin = ue.Margin(slice_size / width, slice_size / height, slice_size / width, slice_size / height)
        self.library.configure_image_brush(widget, self.textures[texture], vector(width, height),
                                           slice_size > 0, margin, WHITE)
        return widget

    def text(self, name, parent, bounds, size, initial="", color=WARM, justify=ue.TextJustify.LEFT):
        label = self.add(ue.TextBlock, name, parent, bounds)
        label.set_text(initial)
        label.set_editor_property("justification", justify)
        self.library.configure_hud_text(label, self.font, size, color)
        return label

    def pictures(self, name, textures, parent, bounds=None):
        switcher = self.add(ue.WidgetSwitcher, name, parent, bounds)
        for index, texture in enumerate(textures):
            self.image(f"{name}{index}", texture, switcher)
        return switcher

    def panel(self, name, parent, bounds=None, **kwargs):
        return self.add(ue.CanvasPanel, name, parent, bounds, visibility=CHILDREN, **kwargs)

    def button(self, name, parent, bounds=None):
        button = self.add(ue.Button, name, parent, bounds, visibility=ue.SlateVisibility.VISIBLE)
        self.library.configure_transparent_button(button, False)
        return button


def anchored(rect, width=1920, height=1080):
    """将设计稿的左上角坐标转换为 CanvasSlot 的锚点和对齐偏移。"""
    ax, ay = rect["anchor"]
    hx, hy = rect["alignment"]
    w, h = rect["width"], rect["height"]
    return (rect["x"] - ax * width + hx * w, rect["y"] - ay * height + hy * h, w, h)


def place(d, kind, name, parent, rect, visibility=CHILDREN):
    return d.add(kind, name, parent, anchored(rect), anchor=rect["anchor"], align=rect["alignment"],
                 visibility=visibility)


def progress(d, monster):
    """按素材定义放置两张独立笔刷。填充由 Slate Mask 裁切原宽。"""
    suffix = "Monster" if monster else "Health"
    d.begin(f"Common/WBP_{suffix}Progress", ue.CastleClippedProgressBarWidget.static_class())
    root = d.panel("ProgressRoot", None)
    if monster:
        d.image("Panel", "Monster_Panel", root, (0, 0, 516, 72))
        d.image("IconPlate", "Monster_IconPlate", root, (14, 11, 48, 48))
        d.image("Skull", "Monster_Skull", root, (22, 19, 32, 32))
        label_box, track_box, fill_box = (74, 11, 426, 24), (74, 39, 426, 20), (77, 41, 420, 15)
    else:
        d.image("Panel", "Panel_Ink", root, (0, 0, 533, 66.5))
        label_box, track_box, fill_box = (15, 9, 503, 24), (15, 34, 503, 20), (18, 36, 497, 15)
    d.text("Label", root, label_box, 15, "敌人击退" if monster else "主塔生命")
    d.text("Readout", root, label_box, 19, color=GOLD, justify=ue.TextJustify.RIGHT)
    d.image("Track", f"{suffix}_Track", root, track_box)
    fill = d.add(ue.ProgressBar, "Fill", root, fill_box)
    d.library.configure_clipped_fill(fill, d.textures[f"{suffix}_Fill"], vector(160, 15),
                                     ue.Margin(6 / 160, 6 / 15, 6 / 160, 6 / 15))
    return d.finish()


def icon_button(d, name, label, icons=(), speeds=(), primary=False):
    d.begin(f"Common/WBP_Btn_{name}")
    root = d.panel("ButtonRoot", None)
    d.pictures("BackgroundStates", PRIMARY if primary else STATES, root, (0, 0, 50, 44))
    if speeds:
        content = d.add(ue.WidgetSwitcher, "IconStates", root, (0, 10, 50, 26))
        for index, speed in enumerate(speeds):
            d.text(f"Speed{index}", content, None, 18, speed, justify=ue.TextJustify.CENTER)
    else:
        d.pictures("IconStates", icons, root, (10, 7, 30, 30))
    d.button("ActionButton", root, (0, 0, 50, 44)).set_tool_tip_text(label)
    return d.finish()


def director(d, layouts):
    health = progress(d, False)
    enemy = progress(d, True)
    controls = {
        "Guide": icon_button(d, "Guide", "操作手册", ("Icon_guide",)),
        "Settings": icon_button(d, "Settings", "设置", ("Icon_settings",)),
        "MainMenu": icon_button(d, "MainMenu", "主菜单", ("Icon_menu",)),
        "Undo": icon_button(d, "Undo", "撤回", ("Icon_undo",)),
        "Redo": icon_button(d, "Redo", "重做", ("Icon_redo",)),
        "Shop": icon_button(d, "Shop", "房间商店", ("Icon_shop",), primary=True),
        "Delete": icon_button(d, "Delete", "清空路径", ("Icon_delete",)),
        "Pause": icon_button(d, "Pause", "暂停或继续", ("Icon_pause", "Icon_resume")),
        "Speed": icon_button(d, "Speed", "切换战斗倍速", speeds=("1×", "2×")),
        "Retry": icon_button(d, "Retry", "重试", ("Icon_retry",)),
    }
    rects = layouts["build"]
    d.begin("Director/WBP_DirectorHUD")
    root = d.panel("HUDRoot", None)
    place(d, health, "MainTowerHealthBar", root, rects[".health"], PASS)
    # 怪物独立套件覆盖旧拆解记录的 65.6 高度，底边距仍是 36。
    meter = {**layouts["battle"]["#enemy-meter"], "y": 972, "height": 72}
    place(d, enemy, "BattleProgressBar", root, meter, PASS)
    phase = place(d, ue.CanvasPanel, "PhasePanel", root, rects[".phase"], PASS)
    d.image("PhaseBackground", "Panel_Ink", phase, (0, 0, 168, 65))
    d.text("PhaseText", phase, (8, 23, 152, 25), 13, "教学", justify=ue.TextJustify.CENTER)
    waypoint = d.panel("WaypointPanel", root, (0, -43, 240, 48), anchor=(.5, 1), align=(.5, 1))
    d.image("WaypointBackground", "Panel_Ink", waypoint, (0, 0, 240, 48))
    d.text("RemainingWaypointText", waypoint, (10, 12, 220, 26), 16, color=MUTED, justify=ue.TextJustify.CENTER)

    def buttons(parent, prefix, kinds):
        for index, kind in enumerate(kinds):
            d.add(controls[kind], f"{prefix}{kind}Button", parent, (9 + 55 * index, 10, 50, 44),
                  visibility=CHILDREN)

    utility = place(d, ue.CanvasPanel, "UtilityPanel", root, rects["#utility"])
    d.image("UtilityTray", "Panel_Tray", utility, (0, 0, 179, 64))
    buttons(utility, "", ("Guide", "Settings", "MainMenu"))
    actions = place(d, ue.CanvasPanel, "ActionsPanel", root, rects["#actions"])
    d.image("ActionTray", "Panel_Tray", actions, (0, 0, 179, 64))
    pages = d.add(ue.WidgetSwitcher, "RightActionSwitcher", actions, (0, 0, 179, 64), visibility=CHILDREN)
    for prefix, kinds in (("Build", ("Undo", "Redo", "Shop")), ("Path", ("Undo", "Redo", "Delete")),
                          ("Battle", ("Pause", "Speed", "Retry"))):
        buttons(d.panel(f"{prefix}Actions", pages), prefix, kinds)
    d.finish()


def economy_and_badges(d, layouts):
    d.begin("Economy/WBP_EconomyHUD")
    root = d.panel("EconomyRoot", None)
    rect = layouts["build"][".wallet"]
    wallet = place(d, ue.CanvasPanel, "Wallet", root, rect, PASS)
    d.image("WalletPanel", "Panel_Ink", wallet, (0, 0, 148, 67.6))
    d.image("CoinIcon", "Coin", wallet, (12, 14, 40, 40))
    d.text("GoldText", wallet, (59, 17, 81, 35), 24)
    d.finish()

    # 视口槽提供左偏移 24 和纵向锚点 12%。设计器只给出 292×47 单行内容。
    d.begin("Items/WBP_BadgeBar")
    row = d.add(ue.HorizontalBox, "BadgeSlots", visibility=CHILDREN)
    badge = require(ue.load_asset(BADGE), f"缺少原六边形徽章底框 {BADGE}")
    for index in range(6):
        overlay = d.add(ue.Overlay, f"Badge{index + 1:02}", row, visibility=CHILDREN)
        if index:
            overlay.slot.set_padding(ue.Margin(2, 0, 0, 0))
        frame = d.add(ue.Image, f"BadgeFrame{index + 1:02}", overlay)
        d.library.configure_image_brush(frame, badge, vector(47, 47), False, ue.Margin(), WHITE)
        icon = d.add(ue.Image, f"BadgeIcon{index + 1:02}", overlay, visibility=ue.SlateVisibility.HIDDEN)
        icon.slot.set_horizontal_alignment(ue.HorizontalAlignment.H_ALIGN_CENTER)
        icon.slot.set_vertical_alignment(ue.VerticalAlignment.V_ALIGN_CENTER)
        # 动态徽章图标由 C++ 订阅装配，WBP 只定义图标的尺寸和顺序。
        d.library.configure_image_brush(icon, None, vector(30, 30), False, ue.Margin(), WHITE)
    d.finish()


def inventory(d, layouts):
    """建造栏显示 10 张等宽卡位，快捷键属于栏位且独立于卡牌数字。"""
    d.begin("BuildBar/WBP_BuildBarSlot")
    root = d.panel("CardRoot", None)
    d.pictures("CardFrames", FRAMES, root, (0, 0, 74, 104))
    d.image("EmptyFrame", "Card_Empty", root, (0, 0, 74, 104))
    # 缩略图上移 4 个逻辑像素，给下方的数字和等级留出独立的行距。
    d.pictures("CardThumbs", THUMBS, root, (5, 15, 64, 56))
    d.text("CardStats", root, (3, 77, 68, 24), 15, color=WARM, justify=ue.TextJustify.CENTER)
    d.image("SelectedFrame", "Card_Selected", root, (0, 0, 74, 104))
    card = d.finish()

    d.begin("BuildBar/WBP_BuildBar")
    root = d.panel("BuildBarRoot", None)
    deck = place(d, ue.CanvasPanel, "Deck", root, layouts["build"]["#deck"])
    d.image("DeckPanel", "Panel_Tray", deck, (0, 0, 866, 185.9))
    d.text("BuildBarStatus", deck, (21, 16, 824, 29), 17, color=WARM, justify=ue.TextJustify.CENTER)
    for index in range(10):
        x = 22 + 83 * index
        d.add(card, f"Slot{index + 1:02}", deck, (x, 49, 74, 104), visibility=ue.SlateVisibility.VISIBLE)
        d.text(f"HotkeyBadge{index + 1:02}", deck, (x, 154, 74, 25), 16,
               str((index + 1) % 10), color=GOLD, justify=ue.TextJustify.CENTER)
    d.finish()


def offer_slot(d):
    """保留原生 3D 卡所需的 162×226 宿主，整卡等比适配新卡座。"""
    d.begin("Shop/WBP_ShopOfferSlot")
    root = d.panel("OfferRoot", None)
    d.pictures("CardFrames", FRAMES, root, (0, 0, 136, 162))
    accent = d.add(ue.Image, "ColorAccentBar", root, (13, 9, 110, 4))
    d.library.configure_image_brush(accent, None, vector(110, 4), False, ue.Margin(), WHITE)
    # 等比宿主在 96×120 画幅中的宽度为 86.02。内衬覆盖整个取景区，倾斜后仍与彩框分层。
    inset = d.add(ue.Image, "PortraitInset", root, (23, 13, 90, 120))
    d.library.configure_image_brush(inset, None, vector(90, 120), False, ue.Margin(), srgb(25, 40, 42))
    scale = d.add(ue.ScaleBox, "PortraitScale", root, (20, 13, 96, 120), visibility=CHILDREN)
    scale.set_stretch(ue.Stretch.SCALE_TO_FIT)
    hold = d.add(ue.SizeBox, "CardHost", scale, visibility=CHILDREN)
    hold.set_width_override(162)
    hold.set_height_override(226)

    sold = d.add(ue.Overlay, "SoldOverlay", root, (0, 0, 136, 162))
    sold_image = d.image("SoldBanner", "Card_Sold", sold)
    sold_image.slot.set_horizontal_alignment(ue.HorizontalAlignment.H_ALIGN_FILL)
    sold_image.slot.set_vertical_alignment(ue.VerticalAlignment.V_ALIGN_FILL)
    sold_text = d.text("SoldText", sold, None, 16, "已售罄", justify=ue.TextJustify.CENTER)
    sold_text.slot.set_horizontal_alignment(ue.HorizontalAlignment.H_ALIGN_CENTER)
    sold_text.slot.set_vertical_alignment(ue.VerticalAlignment.V_ALIGN_CENTER)
    hint = d.add(ue.Border, "MergeHintBadge", root, (52, 14, 79, 22))
    hint.set_brush_color(ue.LinearColor(.06, .12, .11, .92))
    hint.set_padding(ue.Margin(4, 0, 4, 0))
    d.text("MergeHintText", hint, None, 12, color=GOLD, justify=ue.TextJustify.CENTER)
    d.pictures("PriceButtonBg", ("Button_Normal", "Button_Pressed", "Button_Disabled"), root, (4, 131, 128, 26))
    d.text("HotkeyText", root, (12, 133, 21, 22), 14, color=MUTED)
    d.image("CoinIcon", "Coin", root, (41, 134, 19, 19))
    d.text("PriceText", root, (63, 133, 61, 22), 14, color=GOLD)
    d.button("PriceButton", root, (4, 131, 128, 26))
    return d.finish()


def bench_slot(d):
    """备战席的空牌、缩略图、数字和售价分层，槽位自身接收鼠标输入。"""
    d.begin("Shop/WBP_ShopBenchSlot")
    root = d.panel("BenchSlotRoot", None)
    d.pictures("CardFrames", FRAMES, root, (0, 0, 38, 57))
    d.image("SlotEmptyBg", "Card_Empty", root, (0, 0, 38, 57))
    d.pictures("CardThumbs", THUMBS, root, (3, 11, 32, 28))
    d.text("HotkeyText", root, (4, 0, 11, 13), 10, color=WARM)
    d.text("CardBadgeText", root, (12, 1, 25, 12), 8, color=DARK, justify=ue.TextJustify.RIGHT)
    d.text("SellPriceText", root, (2, 37, 34, 19), 13, color=GOLD, justify=ue.TextJustify.CENTER)
    return d.finish()


SHOP_DETAIL_HEIGHT = 264


def shop_detail(d):
    d.begin("Shop/WBP_ShopCardDetail")
    root = d.panel("DetailRoot", None)
    # 文本布局保持原高度，底板向下延伸 16 个逻辑像素以留出下边距。
    d.image("PanelBg", "Panel_Paper", root, (0, 0, 254, SHOP_DETAIL_HEIGHT))
    accent = d.add(ue.Image, "ColorAccent", root, (16, 12, 222, 4))
    d.library.configure_image_brush(accent, None, vector(222, 4), False, ue.Margin(), WHITE)
    d.text("BuildingNameText", root, (16, 20, 222, 27), 18, color=DARK)
    d.text("CardIdentityText", root, (16, 49, 222, 22), 13, color=DARK)
    body = d.text("MechanismText", root, (16, 71, 222, 104), 12, color=DARK)
    body.set_auto_wrap_text(True)
    hint = d.text("SynergyHintText", root, (16, 178, 222, 57), 11, color=DARK)
    hint.set_auto_wrap_text(True)
    return d.finish()


def shop(d, layouts):
    """厂内商品与背包继续由商店组件同步。设计器只定义可见层与命中区域。"""
    offer, bench, detail = offer_slot(d), bench_slot(d), shop_detail(d)
    d.begin("Shop/WBP_RoomShop")
    root = d.panel("ShopRoot", None)
    rects = layouts["shop"]
    header = place(d, ue.CanvasPanel, "ShopHeader", root, rects[".shop-header"])
    d.image("TopBarBg", "Panel_Ink", header, (0, 0, 1832, 68))
    d.text("Title", header, (17, 22, 138, 29), 20, "房间商店")
    d.image("TopCoinIcon", "Coin", header, (153, 17, 35, 35))
    d.text("GoldValueText", header, (197, 22, 106, 30), 21, color=GOLD)
    d.image("TopTowerIcon", "Icon_tower", header, (335, 16, 33, 33))
    d.text("TowerRoomSummaryText", header, (380, 11, 275, 26), 17)
    d.image("TowerExpTrack", "Health_Track", header, (380, 42, 218, 13))
    tower_progress = d.add(ue.ProgressBar, "TowerExpBar", header, (383, 44, 212, 8))
    d.library.configure_clipped_fill(tower_progress, d.textures["Monster_Fill"], vector(160, 15),
                                    ue.Margin(6 / 160, 6 / 15, 6 / 160, 6 / 15))
    d.text("WavePhaseText", header, (728, 22, 420, 30), 18, color=GOLD, justify=ue.TextJustify.CENTER)
    d.image("FoilBackground", "Button_Normal", header, (1527, 11, 163, 46))
    d.text("FoilLabel", header, (1531, 22, 155, 27), 15, justify=ue.TextJustify.CENTER)
    d.button("FoilPreview", header, (1527, 11, 163, 46))
    for name, icon, x, tooltip in (("PeekButton", "peek", 1704, "按住透视"),
                                   ("TopCloseButton", "close", 1765, "关闭商店")):
        d.image(name + "Bg", "Button_Normal", header, (x, 11, 52, 46))
        d.image("PeekIcon" if icon == "peek" else "TopCloseIcon", f"Icon_{icon}", header, (x + 11, 19, 30, 30))
        d.button(name, header, (x, 11, 52, 46)).set_tool_tip_text(tooltip)

    detail_rect = {**rects["#shop-detail"], "height": SHOP_DETAIL_HEIGHT}
    place(d, detail, "CardDetailPanel", root, detail_rect, PASS)
    toast = d.add(ue.Border, "ToastContainer", root, (0, 121, 490, 42), anchor=(.5, 0), align=(.5, 0))
    toast.set_padding(ue.Margin(8, 7, 8, 6))
    toast.set_brush_color(ue.LinearColor(.038, .075, .066, .96))
    d.text("StatusText", toast, None, 18, justify=ue.TextJustify.CENTER)

    bench_root = place(d, ue.CanvasPanel, "BenchSection", root, rects[".bench"])
    d.image("BenchBg", "Panel_Tray", bench_root, (0, 0, 417, 108.2))
    d.text("BenchHeaderText", bench_root, (9, 7, 399, 25), 16, justify=ue.TextJustify.CENTER)
    for index in range(10):
        d.add(bench, f"BenchSlot{index + 1:02}", bench_root, (11 + 40 * index, 33, 38, 57), visibility=CHILDREN)

    dock = place(d, ue.CanvasPanel, "DockSection", root, rects[".market"])
    d.image("DockBg", "Panel_Tray", dock, (0, 0, 1220, 185.9))
    d.image("LeftTowerIcon", "Icon_tower", dock, (19, 18, 25, 25))
    d.text("TowerLevelText", dock, (49, 19, 135, 26), 14)
    d.text("RoomLimitText", dock, (19, 52, 150, 25), 15)
    d.pictures("RefreshBgStates", ("Button_Normal", "Button_Pressed"), dock, (13, 89, 168, 77))
    d.image("RefreshIcon", "Icon_refresh", dock, (23, 102, 30, 30))
    d.text("RefreshLabel", dock, (60, 102, 116, 25), 15)
    d.text("RefreshCostText", dock, (61, 129, 105, 25), 14, color=GOLD)
    d.button("RefreshButton", dock, (13, 89, 168, 77))
    for index in range(6):
        d.add(offer, f"OfferSlot{index + 1:02}", dock, (194 + 139 * index, 11, 136, 162), visibility=ue.SlateVisibility.VISIBLE)

    drop = d.add(ue.Overlay, "SellDropOverlay", dock, (194, 11, 831, 162), visibility=ue.SlateVisibility.VISIBLE)
    drop_body = d.panel("SellDropContent", drop)
    drop_body.slot.set_horizontal_alignment(ue.HorizontalAlignment.H_ALIGN_FILL)
    drop_body.slot.set_vertical_alignment(ue.VerticalAlignment.V_ALIGN_FILL)
    d.image("SellDropBg", "Panel_Ink", drop_body, (0, 0, 831, 162))
    d.image("SellDropIcon", "Icon_sell", drop_body, (396, 24, 39, 39))
    d.text("SellDropTitleText", drop_body, (12, 70, 807, 34), 20, "松开出售", justify=ue.TextJustify.CENTER)
    d.text("SellDropPriceText", drop_body, (12, 109, 807, 30), 17, color=GOLD, justify=ue.TextJustify.CENTER)

    target = d.add(ue.Overlay, "RightSellTarget", dock, (1037, 16, 170, 70), visibility=ue.SlateVisibility.VISIBLE)
    target_body = d.panel("RightSellContent", target)
    target_body.slot.set_horizontal_alignment(ue.HorizontalAlignment.H_ALIGN_FILL)
    target_body.slot.set_vertical_alignment(ue.VerticalAlignment.V_ALIGN_FILL)
    d.image("RightSellBg", "Panel_Ink", target_body, (0, 0, 170, 70))
    d.image("RightSellIcon", "Icon_sell", target_body, (18, 20, 31, 31))
    d.text("RightSellText", target_body, (57, 23, 106, 26), 15, "出售")
    d.pictures("CloseBgStates", ("Button_Primary", "Button_PrimaryPressed"), dock, (1037, 97, 170, 69))
    d.text("CloseLabel", dock, (1041, 119, 162, 27), 17, "继续建造", color=DARK, justify=ue.TextJustify.CENTER)
    d.button("CloseButton", dock, (1037, 97, 170, 69))
    d.finish()

def publish(art_directory):
    """按父子依赖顺序发布，任一资产生成失败就停止。"""
    textures, parts, layouts = import_kit(art_directory)
    designer = Designer(textures, parts)
    director(designer, layouts)
    economy_and_badges(designer, layouts)
    inventory(designer, layouts)
    shop(designer, layouts)
    ue.log("局内 HUD 发布完成：56 张切图、三态 HUD、金币、徽章、建造栏与商店。")


if __name__ == "__main__":
    publish(require(os.environ.get("CASTLE_GAMEPLAY_HUD_ART"), "缺少 CASTLE_GAMEPLAY_HUD_ART"))
