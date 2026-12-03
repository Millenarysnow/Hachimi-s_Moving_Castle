"""在受管 Editor 中用已入库 HUDKit 发布抽卡、背包与建造栏 WBP。"""

import unreal as ue

UI = "/Game/MovingCastle/UI"
KIT = f"{UI}/HUDKit"
FONT = "/Game/MovingCastle/Fonts/MicrosoftYaHei_Font"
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



def require(value, message):
    if not value:
        raise RuntimeError(message)
    return value


def vector(x, y):
    return ue.Vector2D(x, y)


def load_kit():
    """严格加载已入库切图。逻辑尺寸沿用素材 @2x 比例，九宫格沿用既有边距。"""
    names = set((*FRAMES, *THUMBS, *STATES, *PRIMARY, "Panel_Ink", "Panel_Tray",
                 "Panel_Paper", "Card_Empty", "Card_Selected", "Coin", "Icon_shop", "Icon_close", "Icon_peek"))
    textures, parts = {}, {}
    for name in sorted(names):
        path = f"{KIT}/{name}"
        texture = require(ue.load_asset(path), f"缺少 HUDKit 切图 {path}")
        require(isinstance(texture, ue.Texture2D), f"{path} 必须为 Texture2D")
        width, height = texture.blueprint_get_size_x(), texture.blueprint_get_size_y()
        require(width > 0 and height > 0 and width % 2 == 0 and height % 2 == 0,
                f"{path} 的 @2x 尺寸无效：{width}×{height}")
        border = 16 if name in ("Panel_Ink", "Panel_Tray", "Panel_Paper") else 0
        if name in STATES or name in PRIMARY:
            border = 12
        # 设计器验证采用原始逻辑尺寸，裁边后尺寸不同的按钮共用同一份九宫格定义。
        logical_size = (88, 54) if border == 12 else (160, 80) if border == 16 else (width // 2, height // 2)
        parts[name] = (*logical_size, border)
        textures[name] = texture
    return textures, parts


class Designer:
    """只在 Editor 设计器写入控件、笔刷、字体与锚点，运行中的 HUD 由 C++ 驱动。"""

    def __init__(self, textures, parts):
        self.textures = textures
        self.parts = parts
        self.font = require(ue.load_asset(FONT), f"缺少字体 {FONT}")
        self.library = ue.CastleUIWBPBuilderLibrary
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


def director(d, layouts):
    def common(name):
        path = f"{UI}/Common/WBP_{name}.WBP_{name}_C"
        return require(ue.load_class(None, path), f"导演 HUD 缺少既有控件 {path}")

    health = common("HealthProgress")
    enemy = common("MonsterProgress")
    controls = {name: common("Btn_" + name) for name in
                ("Guide", "Settings", "MainMenu", "Undo", "Redo", "Delete", "Pause", "Speed", "Retry", "Shop")}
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


def design_rect(x, y, width, height, anchor, alignment):
    """将现有 HUD 的边距与视口锚点转换成统一布局描述。"""
    return dict(x=x, y=y, width=width, height=height, anchor=anchor, alignment=alignment)


def card_slot(d, path, native, slot_width=74, slot_height=104):
    """快捷栏与储物格共用玩法色、缩略图、选框和右下角数量。"""
    d.begin(path, native.static_class())
    root = d.panel("CardRoot", None)
    d.pictures("CardFrames", FRAMES, root, (0, 0, slot_width, slot_height))
    d.image("EmptyFrame", "Card_Empty", root, (0, 0, slot_width, slot_height))
    d.pictures("CardThumbs", THUMBS, root, (5, 15, slot_width - 10, 56))
    d.text("CardStats", root, (3, 77, slot_width - 6, 24), 15, justify=ue.TextJustify.CENTER)
    d.image("SelectedFrame", "Card_Selected", root, (0, 0, slot_width, slot_height))
    d.text("StackCountText", root, (5, 5, slot_width - 10, 18), 11, color=GOLD,
           justify=ue.TextJustify.RIGHT)
    return d.finish()


def build_bar(d):
    card = card_slot(d, "BuildBar/WBP_BuildBarSlot", ue.CastleBuildBarSlotWidget)
    d.begin("BuildBar/WBP_BuildBar", ue.CastleBuildBarWidget.static_class())
    root = d.panel("BuildBarRoot", None)
    deck = d.panel("Deck", root, (0, -18, 866, 185.9), anchor=(.5, 1), align=(.5, 1))
    d.image("DeckPanel", "Panel_Tray", deck, (0, 0, 866, 185.9))
    d.text("BuildBarStatus", deck, (21, 16, 824, 29), 17, justify=ue.TextJustify.CENTER)
    for index in range(10):
        x = 22 + 83 * index
        d.add(card, f"Slot{index + 1:02}", deck, (x, 49, 74, 104), visibility=ue.SlateVisibility.VISIBLE)
        d.text(f"HotkeyBadge{index + 1:02}", deck, (x, 154, 74, 25), 16,
               str((index + 1) % 10), color=GOLD, justify=ue.TextJustify.CENTER)
    d.finish()


def card_detail(d):
    d.begin("Cards/WBP_CardDetail", ue.CastleCardDetailWidget.static_class())
    root = d.panel("DetailRoot", None)
    d.image("PanelBg", "Panel_Paper", root, (0, 0, 320, 220))
    accent = d.add(ue.Image, "ColorAccent", root, (16, 12, 288, 4))
    d.library.configure_image_brush(accent, None, vector(288, 4), False, ue.Margin(), WHITE)
    d.text("BuildingNameText", root, (16, 20, 288, 27), 18, color=DARK)
    d.text("CardIdentityText", root, (16, 49, 288, 22), 13, color=DARK)
    d.text("MechanismText", root, (16, 74, 288, 88), 13, color=DARK).set_auto_wrap_text(True)
    d.text("SynergyHintText", root, (16, 165, 288, 42), 12, color=DARK).set_auto_wrap_text(True)
    return d.finish()


def put_button(d, name, parent, rect, text=None, label=None, icon=None, primary=False):
    """绑定真实按钮并借用 HUDKit 背景；标签由运行时余额刷新。"""
    x, y, width, height = rect
    image = "Button_Primary" if primary else "Button_Normal"
    d.image(name + "Bg", image, parent, rect)
    if label:
        d.text(label, parent, (x + 4, y + 12, width - 8, height - 12), 16, text or "",
               color=DARK if primary else WARM, justify=ue.TextJustify.CENTER)
    if icon:
        key = "PeekIcon" if icon == "Icon_peek" else name + "Icon"
        d.image(key, icon, parent, (x + (width - 26) / 2, y + (height - 26) / 2, 26, 26))
    button = d.button(name, parent, rect)
    if text:
        button.set_tool_tip_text(text)
    return button


def inventory(d, detail):
    slot_class = card_slot(d, "Inventory/WBP_InventorySlot", ue.CastleInventorySlotWidget)
    d.begin("Inventory/WBP_Inventory", ue.CastleInventoryWidget.static_class())
    root = d.add(ue.CanvasPanel, "InventoryRoot", visibility=CHILDREN)
    panel = d.panel("InventoryPanel", root, (0, 0, 936, 700), anchor=(.5, .5), align=(.5, .5))
    d.image("Backdrop", "Panel_Ink", panel, (0, 0, 936, 700))
    d.text("Title", panel, (36, 23, 370, 38), 25, "背包")
    put_button(d, "CloseButton", panel, (850, 16, 53, 46), "关闭背包（Tab）", icon="Icon_close")
    scroll = d.add(ue.ScrollBox, "StorageScroll", panel, (36, 72, 864, 448), visibility=ue.SlateVisibility.VISIBLE)
    scroll.set_editor_property("clipping", ue.WidgetClipping.CLIP_TO_BOUNDS)
    storage = d.add(ue.UniformGridPanel, "StorageGrid", scroll, visibility=CHILDREN)
    storage.set_min_desired_slot_width(83)
    storage.set_min_desired_slot_height(110)
    storage.set_slot_padding(ue.Margin(4, 3, 4, 3))
    d.image("HotbarTray", "Panel_Tray", panel, (26, 532, 884, 154))
    d.text("StatusText", panel, (39, 528, 750, 23), 15, color=GOLD)
    hotbar = d.add(ue.UniformGridPanel, "HotbarGrid", panel, (36, 551, 830, 108), visibility=CHILDREN)
    hotbar.set_slot_padding(ue.Margin(4, 2, 4, 2))
    for index in range(10):
        d.text(f"Hotkey{index + 1}", panel, (36 + 83 * index, 660, 83, 21), 13,
               str((index + 1) % 10), color=GOLD, justify=ue.TextJustify.CENTER)
    d.add(slot_class, "CursorCard", root, (0, 0, 74, 104))
    d.add(detail, "CardDetail", root, (0, 0, 320, 220))
    d.finish()


def gacha(d, detail):
    d.begin("Gacha/WBP_RoomGacha", ue.CastleGachaWidget.static_class())
    root = d.panel("GachaRoot", None)
    header = d.panel("Header", root, (0, 25, 1230, 92), anchor=(.5, 0), align=(.5, 0))
    d.image("HeaderBg", "Panel_Ink", header, (0, 0, 1230, 92))
    d.text("Title", header, (25, 20, 190, 42), 26, "房间抽卡")
    d.image("GoldIcon", "Coin", header, (221, 20, 36, 36))
    d.text("GoldText", header, (269, 25, 160, 33), 20, color=GOLD)
    d.text("FreeText", header, (431, 25, 220, 33), 19, color=MUTED)
    d.text("StatusText", header, (25, 63, 1145, 23), 16, color=GOLD)
    put_button(d, "FoilButton", header, (880, 15, 153, 45), "切换箔光", label="FoilLabel")
    put_button(d, "PeekButton", header, (1048, 15, 55, 45), "按住透视", icon="Icon_peek")
    put_button(d, "CloseButton", header, (1116, 15, 55, 45), "关闭抽卡（B）", icon="Icon_close")
    single = d.add(ue.SizeBox, "SingleResult", root, (0, -5, 162, 226), anchor=(.5, .5), align=(.5, .5), visibility=CHILDREN)
    single.set_width_override(162)
    single.set_height_override(226)
    grid = d.add(ue.UniformGridPanel, "ResultsGrid", root, (0, -5, 870, 472), anchor=(.5, .5), align=(.5, .5), visibility=CHILDREN)
    grid.set_slot_padding(ue.Margin(5, 5, 5, 5))
    d.add(detail, "CardDetail", root, (-463, -5, 320, 220), anchor=(.5, .5), align=(1, .5))
    controls = d.panel("DrawControls", root, (0, -28, 810, 132), anchor=(.5, 1), align=(.5, 1))
    d.image("ControlsBg", "Panel_Tray", controls, (0, 0, 810, 132))
    put_button(d, "SingleButton", controls, (26, 24, 246, 52), "单抽", label="SingleLabel", primary=True)
    put_button(d, "TenButton", controls, (286, 24, 246, 52), "十连", label="TenLabel", primary=True)
    put_button(d, "BottomCloseButton", controls, (546, 24, 235, 52), "继续建造", label="CloseLabel")
    d.text("ProbabilityText", controls, (26, 88, 756, 30), 15, color=MUTED, justify=ue.TextJustify.CENTER)
    d.finish()


def publish():
    """按依赖顺序生成控件；只保存本次范围内的蓝图。"""
    designer = Designer(*load_kit())
    detail = card_detail(designer)
    build_bar(designer)
    inventory(designer, detail)
    gacha(designer, detail)
    # 主 HUD 四角仍按既有边角锚点放置，局内抽卡入口复用原图标。
    director(designer, {
        "build": {
            ".health": design_rect(44, 32, 533, 66.5, (0, 0), (0, 0)),
            ".phase": design_rect(876, 32, 168, 65, (.5, 0), (.5, 0)),
            "#utility": design_rect(44, 980, 179, 64, (0, 1), (0, 1)),
            "#actions": design_rect(1697, 980, 179, 64, (1, 1), (1, 1)),
        },
        "battle": {"#enemy-meter": design_rect(702, 972, 516, 72, (.5, 1), (.5, 1))},
    })
    ue.log("已发布抽卡、背包、详情、快捷栏与导演 HUD。")


if __name__ == "__main__":
    publish()
