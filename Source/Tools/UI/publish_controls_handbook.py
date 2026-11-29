"""在托管 Unreal Editor 的 Python 环境中导入操作手册切图并发布 WBP_CastleGuideBook。

在 Unreal Python 中通过环境变量 CASTLE_HANDBOOK_ART 指定 Hachimis_Controls_Handbook_UI 目录，
或用 runpy.run_path 加载后调用 publish(目录)。不保存地图或其他无关资产。
"""

import os
import struct
from pathlib import Path

import unreal as ue


UI_ROOT = "/Game/MovingCastle/UI"
HANDBOOK_KIT = f"{UI_ROOT}/ControlsHandbook"
GUIDE_BOOK_PATH = f"{UI_ROOT}/Dialogue/WBP_CastleGuideBook"
GUIDE_BUTTON_PATH = f"{UI_ROOT}/Common/WBP_Btn_Guide"

# 严格对应 WBP_CastleGuideBook 引用的 21 张 @2x PNG 切图及精确源像素尺寸。
# Entry_* 四张与现有 HUDKit/Button_* 重复，左下角问号沿用统一 HUDKit 按钮套件。
HANDBOOK_ASSETS = {
    "Frame_Fill": (2304, 1440),
    "Frame_Rim": (2304, 1440),
    "Panel_Parchment": (1074, 892),
    "Title_Rule_Left": (230, 30),
    "Title_Rule_Right": (230, 30),
    "Scrim": (4, 4),
    "Close_Normal": (96, 96),
    "Close_Hover": (96, 96),
    "Close_Pressed": (96, 96),
    "Close_Icon": (60, 60),
    "Tab_Normal": (392, 106),
    "Tab_Hover": (392, 106),
    "Tab_Pressed": (392, 106),
    "Tab_Selected": (392, 106),
    "Icon_guide": (96, 96),
    "Icon_route": (96, 96),
    "Icon_battle": (96, 96),
    "Icon_shop": (96, 96),
    "Icon_island": (96, 96),
    "Keycap_Short": (56, 52),
    "Keycap_Wide": (156, 52),
}


def require(condition, message):
    """条件不成立时直接抛错中止，严禁兜底生成替代资源。"""
    if not condition:
        raise RuntimeError(message)
    return condition


def configure_handbook_textures():
    """配置已导入的 21 张操作手册贴图的 UI 属性并保存（不触发 Interchange 重导，可安全在回调中调用）。"""
    configured = {}
    for name in HANDBOOK_ASSETS:
        asset_path = f"{HANDBOOK_KIT}/{name}"
        texture = require(ue.load_asset(asset_path), f"操作手册贴图 {asset_path} 缺失或加载失败")
        require(isinstance(texture, ue.Texture2D), f"{asset_path} 不是 Texture2D")
        texture.set_editor_property("lod_group", ue.TextureGroup.TEXTUREGROUP_UI)
        texture.set_editor_property("compression_settings", ue.TextureCompressionSettings.TC_EDITOR_ICON)
        texture.set_editor_property("srgb", True)
        texture.set_editor_property("mip_gen_settings", ue.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        texture.set_editor_property("never_stream", True)
        require(ue.EditorAssetLibrary.save_loaded_asset(texture, False), f"保存操作手册贴图 {asset_path} 失败")
        configured[name] = texture
    return configured


def import_handbook_textures(art_directory):
    """先校验全部 21 张 @2x PNG 的文件存在与像素尺寸，再批量导入并设置 UI 纹理属性。

    注意：UE 5.8 的 Interchange 导入器会在 import_asset_tasks 内驱动主线程任务队列，
    请从编辑器 Python 控制台直接运行本函数，不要在 TaskGraph 回调中调用。
    """
    assets_dir = Path(art_directory) / "assets"
    require(assets_dir.is_dir(), f"操作手册素材目录不存在：{assets_dir}")

    tasks = []
    for name, expected_size in HANDBOOK_ASSETS.items():
        png_path = assets_dir / f"{name}@2x.png"
        require(png_path.is_file(), f"缺少操作手册切图源文件：{png_path}")
        with png_path.open("rb") as handle:
            header = handle.read(24)
        require(
            header[:8] == b"\x89PNG\r\n\x1a\n"
            and struct.unpack(">II", header[16:24]) == expected_size,
            f"切图 {png_path} 的 PNG 头或像素尺寸不等于期望值 {expected_size}",
        )
        task = ue.AssetImportTask()
        task.filename = str(png_path)
        task.destination_path = HANDBOOK_KIT
        task.destination_name = name
        task.automated = True
        task.replace_existing = True
        task.save = False
        tasks.append(task)

    ue.AssetToolsHelpers.get_asset_tools().import_asset_tasks(tasks)
    return configure_handbook_textures()


def verify_cook_dependencies():
    """核对 WBP_CastleGuideBook 通过引擎原生引用链硬依赖全部 21 张操作手册切图。"""
    registry = ue.AssetRegistryHelpers.get_asset_registry()
    registry.scan_files_synchronous([GUIDE_BOOK_PATH], True)
    options = ue.AssetRegistryDependencyOptions(
        include_soft_package_references=False,
        include_hard_package_references=True,
        include_searchable_names=False,
        include_soft_management_references=False,
        include_hard_management_references=False,
    )
    deps = set(str(dep) for dep in registry.get_dependencies(GUIDE_BOOK_PATH, options))
    expected = {f"{HANDBOOK_KIT}/{name}" for name in HANDBOOK_ASSETS}
    missing = sorted(expected - deps)
    require(not missing, f"{GUIDE_BOOK_PATH} 缺少对以下操作手册贴图的硬引用：{missing}")
    return len(expected)


def configure_and_publish():
    """在 21 张切图已存在时，仅刷新 UI 纹理属性、发布 WBP_CastleGuideBook 与问号提示并校验引用链。"""
    configured = configure_handbook_textures()
    require(
        ue.CastleFortressUIPublisherLibrary.publish_controls_handbook_widget(),
        "C++ 发布 WBP_CastleGuideBook 或 WBP_Btn_Guide 失败，请检查 Output Log",
    )
    verified_count = verify_cook_dependencies()
    ue.log(
        f"操作手册资产发布完成：校验 {len(configured)} 张切图，已发布 {GUIDE_BOOK_PATH} 与 {GUIDE_BUTTON_PATH}，"
        f"原生硬引用覆盖 {verified_count}/{len(HANDBOOK_ASSETS)} 张贴图。"
    )


def publish(art_directory):
    """执行完整发布：导入 21 张贴图 -> C++ 构建编译 WBP_CastleGuideBook 与问号提示 -> 校验引用链。"""
    import_handbook_textures(art_directory)
    configure_and_publish()


if __name__ == "__main__":
    art_dir = os.environ.get("CASTLE_HANDBOOK_ART")
    require(art_dir, "请通过环境变量 CASTLE_HANDBOOK_ART 指定 Hachimis_Controls_Handbook_UI 目录")
    publish(art_dir)
