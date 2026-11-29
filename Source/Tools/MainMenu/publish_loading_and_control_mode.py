"""在托管 UE Editor 中发布加载动画或操作模式切图，并更新开始地图。"""
from pathlib import Path
import struct
import sys

import unreal


START_MAP = "/Game/MovingCastle/Maps/StartMenu"
LOADING = "/Game/MovingCastle/UI/Loading"
MENU = "/Game/MovingCastle/UI/MainMenu"
FONT = "/Game/MovingCastle/Fonts/MicrosoftYaHei_Font"
GAMEPLAY_ASSETS = (
    "/Game/MovingCastle/Data/Director/DA_DirectorConfig",
)
# 蓝图类必须按生成类（_C）写入 GameplayPreloadClasses，避免 Cook 剥离编辑器态 UBlueprint 导致打包后预加载失败。
GAMEPLAY_CLASSES = (
    "/Game/MovingCastle/UI/Director/WBP_DirectorHUD.WBP_DirectorHUD_C",
)
# 与 ACastleMenuStage 的画刷顺序一致，文件尺寸使用套件原始像素。
CONTROL_MODE_ART = (
    ("T_ModeDialog_Frame", (1090, 596)),
    ("T_ModeCard_Normal", (501, 388)),
    ("T_ModeCard_Selected", (501, 388)),
    ("T_ModePreview_Classic", (461, 123)),
    ("T_ModePreview_Design", (461, 123)),
)


def require(value, message):
    """发现缺失内容立即报出实际源文件或目标资产。"""
    if not value:
        raise RuntimeError(message)
    return value


def import_ui_textures(entries):
    """批量导入，检查原始尺寸后保存 UI 压缩、无 mip 且驻留的纹理。"""
    tasks = []
    for source, destination, name, size in entries:
        require(source.is_file(), f"缺少纹理源文件 {source}")
        # PNG 的 IHDR 在导入前即可验证。刚导入的 UTexture2D 可能还在编译平台纹理，
        # 此时 BlueprintGetSizeX/Y 返回的值尚不能用来判断源文件是否合格。
        with source.open("rb") as png:
            header = png.read(24)
        require(len(header) == 24 and header[:8] == b"\x89PNG\r\n\x1a\n" and header[12:16] == b"IHDR",
                f"纹理源文件缺少有效的 PNG 头 {source}")
        actual_size = struct.unpack(">II", header[16:24])
        require(actual_size == size, f"纹理 {source} 的原始尺寸 {actual_size} 与 {size} 不符")
        task = unreal.AssetImportTask()
        task.filename = str(source)
        task.destination_path = destination
        task.destination_name = name
        task.automated = True
        task.replace_existing = True
        task.save = False
        task.factory = unreal.TextureFactory()
        tasks.append(task)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks(tasks)
    textures = []
    for (source, destination, name, _size), task in zip(entries, tasks, strict=True):
        imported = task.get_objects()
        path = f"{destination}/{name}.{name}"
        require(len(imported) == 1 and isinstance(imported[0], unreal.Texture2D), f"导入纹理失败 {source}")
        texture = imported[0]
        require(texture.get_path_name() == path, f"纹理 {source} 的保存路径与 {path} 不符")
        texture.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_UI)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_EDITOR_ICON)
        texture.set_editor_property("srgb", True)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        texture.set_editor_property("never_stream", True)
        require(unreal.EditorAssetLibrary.save_loaded_asset(texture, False), f"保存纹理失败 {path}")
        textures.append(texture)
    return textures


def bind_stage(property_name, value):
    """只保存开始地图上现有的唯一舞台，避免覆盖同一关卡里的其他美术引用。"""
    level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    require(level.load_level(START_MAP), f"无法打开开始地图 {START_MAP}")
    stage_class = require(unreal.load_class(None, "/Script/Moving_Castle.CastleMenuStage"), "缺少菜单舞台 C++ 类")
    editor = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    stages = [actor for actor in editor.get_all_level_actors() if actor.get_class() == stage_class]
    require(len(stages) == 1, f"{START_MAP} 必须包含唯一的菜单舞台，实际数量 {len(stages)}")
    stages[0].set_editor_property(property_name, value)
    world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    require(unreal.EditorLoadingAndSavingUtils.save_map(world, START_MAP), f"保存开始地图失败 {START_MAP}")


def publish(frames_folder):
    """发布加载界面。配置路径与 DefaultGame.ini 使用同一对象名。"""
    font = require(unreal.load_asset(FONT), f"缺少中文字体 {FONT}")
    paper = require(unreal.load_asset(f"{MENU}/T_StartMenuPaper"), "缺少开始菜单纸纹 T_StartMenuPaper")
    gameplay = [require(unreal.load_asset(path), f"缺少地图预热资源 {path}") for path in GAMEPLAY_ASSETS]
    gameplay_classes = [require(unreal.load_class(None, path), f"缺少地图预热蓝图类 {path}") for path in GAMEPLAY_CLASSES]
    frames = import_ui_textures([
        (frames_folder / f"Hachimis_Loading_{index:04}.png", LOADING, f"T_Loading_{index:04}", (512, 512))
        for index in range(1, 49)
    ])
    config_class = require(unreal.load_class(None, "/Script/Moving_Castle.CastleLoadingScreenDataAsset"),
                           "缺少加载配置 C++ 类 CastleLoadingScreenDataAsset")
    name = "DA_LoadingScreenConfig"
    path = f"{LOADING}/{name}"
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        config = require(unreal.load_asset(path), f"无法读取已发布的加载配置 {path}")
    else:
        factory = unreal.DataAssetFactory()
        factory.set_editor_property("data_asset_class", config_class)
        config = require(unreal.AssetToolsHelpers.get_asset_tools().create_asset(name, LOADING, config_class, factory),
                         f"无法创建加载配置 {path}")
    config.set_editor_property("frames", frames)
    config.set_editor_property("paper", paper)
    config.set_editor_property("font", font)
    config.set_editor_property("frames_per_second", 24.0)
    config.set_editor_property("minimum_display_seconds", 0.8)
    config.set_editor_property("gameplay_preload_assets", [unreal.SoftObjectPath(obj.get_path_name()) for obj in gameplay])
    config.set_editor_property("gameplay_preload_classes", gameplay_classes)
    require(unreal.EditorAssetLibrary.save_loaded_asset(config, False), f"保存加载配置失败 {path}")

    bind_stage("loading_screen_config", config)
    unreal.log(f"已发布 {path} 及其 48 帧，并绑定至 {START_MAP}")


def publish_control_mode(kit_folder):
    """仅发布套件五张切图，加载资源及原菜单切图继续使用已有引用。"""
    destination = f"{MENU}/ControlModeKit"
    textures = import_ui_textures([
        (kit_folder / "assets" / f"{name}.png", destination, name, size)
        for name, size in CONTROL_MODE_ART
    ])
    bind_stage("control_mode_textures", textures)
    unreal.log(f"已发布 {destination} 的 5 张操作模式切图，并绑定至 {START_MAP}")


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--control-mode":
        publish_control_mode(Path(sys.argv[2]))
    else:
        require(len(sys.argv) == 2, "请传入 48 帧 PNG 源目录，或 --control-mode 与模式套件目录")
        publish(Path(sys.argv[1]))
