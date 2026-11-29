"""在受管 UE Editor 中创建并配置玩法核心引用链资产（纯数据蓝图与 DataAsset，零蓝图逻辑节点）。"""
from collections import deque
import unreal


def require(value, message):
    """任何必需资产、类或保存动作失败立即中断，不做静默兜底。"""
    if not value:
        raise RuntimeError(message)
    return value


def load_asset_strict(path):
    """严格加载普通资产，失败立即报错。"""
    return require(unreal.load_asset(path), f"无法加载必需资产: {path}")


def load_class_strict(path):
    """严格加载 C++ 类或蓝图生成类（_C），失败立即报错。"""
    return require(unreal.load_class(None, path), f"无法加载必需类: {path}")


def create_or_load_data_asset(directory, name, cpp_class_path):
    """创建或打开指定类型的 UDataAsset。"""
    asset_path = f"{directory}/{name}"
    asset_class = load_class_strict(cpp_class_path)
    if unreal.EditorAssetLibrary.does_asset_exist(asset_path):
        asset = load_asset_strict(asset_path)
        require(asset.get_class() == asset_class, f"{asset_path} 的类 {asset.get_class().get_path_name()} 与 {cpp_class_path} 不符")
        return asset
    factory = unreal.DataAssetFactory()
    factory.set_editor_property("data_asset_class", asset_class)
    asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(name, directory, asset_class, factory)
    return require(asset, f"创建 DataAsset 失败: {asset_path}")


def create_or_load_pure_blueprint(directory, name, parent_cpp_class_path):
    """创建或打开仅配置默认属性的纯数据蓝图子类（不包含任何蓝图逻辑节点）。"""
    asset_path = f"{directory}/{name}"
    parent_class = load_class_strict(parent_cpp_class_path)
    if unreal.EditorAssetLibrary.does_asset_exist(asset_path):
        bp = load_asset_strict(asset_path)
        require(isinstance(bp, unreal.Blueprint), f"{asset_path} 不是 Blueprint 资产")
    else:
        factory = unreal.BlueprintFactory()
        factory.set_editor_property("parent_class", parent_class)
        bp = unreal.AssetToolsHelpers.get_asset_tools().create_asset(name, directory, unreal.Blueprint, factory)
        require(isinstance(bp, unreal.Blueprint), f"创建蓝图失败: {asset_path}")
    gen_class = require(bp.generated_class(), f"蓝图 {asset_path} 缺少 generated_class")
    require(unreal.MathLibrary.class_is_child_of(gen_class, parent_class),
            f"蓝图 {asset_path} 的生成类不是 {parent_cpp_class_path} 的子类")
    return bp, gen_class, require(unreal.get_default_object(gen_class), f"蓝图 {asset_path} 缺少 CDO")


def compile_and_save_blueprint(bp, label):
    """编译纯数据蓝图并保存至磁盘，确保属性与引用表已刷新。"""
    unreal.BlueprintEditorLibrary.compile_blueprint(bp)
    require(unreal.EditorAssetLibrary.save_loaded_asset(bp, False), f"保存蓝图失败: {label}")
    gen_class = require(bp.generated_class(), f"编译后蓝图 {label} 缺少 generated_class")
    return gen_class


def configure_runtime_assets_data_asset():
    """创建并填写全局运行时资产表 DA_CastleRuntimeAssets。"""
    da = create_or_load_data_asset(
        "/Game/MovingCastle/Data",
        "DA_CastleRuntimeAssets",
        "/Script/Moving_Castle.CastleRuntimeAssetsDataAsset",
    )
    da.set_editor_property("director_config", load_asset_strict("/Game/MovingCastle/Data/Director/DA_DirectorConfig"))
    da.set_editor_property("dialogue_widget_class", load_class_strict("/Game/MovingCastle/UI/Dialogue/WBP_CastleDialogue.WBP_CastleDialogue_C"))
    da.set_editor_property("guide_data", load_asset_strict("/Game/MovingCastle/Data/Tutorial/DA_CastleGuideEntries"))
    da.set_editor_property("guide_popup_widget_class", load_class_strict("/Game/MovingCastle/UI/Dialogue/WBP_CastleGuidePopup.WBP_CastleGuidePopup_C"))
    da.set_editor_property("guide_book_widget_class", load_class_strict("/Game/MovingCastle/UI/Dialogue/WBP_CastleGuideBook.WBP_CastleGuideBook_C"))
    da.set_editor_property("hover_outline_material", load_asset_strict("/Game/MovingCastle/Rendering/PostProcess/M_PP_HoverOutline"))
    da.set_editor_property("patrol_line_mesh", load_asset_strict("/Game/PathTracer/Meshes/SM_Cylinder_Line"))
    da.set_editor_property("patrol_line_material", load_asset_strict("/Game/MovingCastle/FX/Navigation/MI_CastlePatrolLine"))
    da.set_editor_property("main_menu_map", load_asset_strict("/Game/MovingCastle/Maps/StartMenu"))
    require(unreal.EditorAssetLibrary.save_loaded_asset(da, False), "保存 DA_CastleRuntimeAssets 失败")
    unreal.log("已保存 /Game/MovingCastle/Data/DA_CastleRuntimeAssets")
    return da


def configure_controller_and_gamemode(runtime_assets):
    """创建纯数据蓝图 BP_CastlePlayerController 与 BP_CastleGameMode，串起控制器 HUD 与全局资产表。"""
    pc_bp, _pc_class, pc_cdo = create_or_load_pure_blueprint(
        "/Game/MovingCastle/BP",
        "BP_CastlePlayerController",
        "/Script/Moving_Castle.CastlePlayerController",
    )
    pc_cdo.set_editor_property("control_settings_class", load_class_strict("/Game/MovingCastle/UI/Common/WBP_ControlSettings.WBP_ControlSettings_C"))
    pc_cdo.set_editor_property("building_demolish_menu_class", load_class_strict("/Game/MovingCastle/UI/Common/WBP_BuildingDemolishMenu.WBP_BuildingDemolishMenu_C"))
    pc_cdo.set_editor_property("temp_build_bar_widget_class", load_class_strict("/Game/MovingCastle/UI/Items/WBP_TempBuildBar.WBP_TempBuildBar_C"))
    pc_cdo.set_editor_property("badge_bar_widget_class", load_class_strict("/Game/MovingCastle/UI/Items/WBP_BadgeBar.WBP_BadgeBar_C"))
    pc_cdo.set_editor_property("badge_replace_modal_widget_class", load_class_strict("/Game/MovingCastle/UI/Items/WBP_BadgeReplaceModal.WBP_BadgeReplaceModal_C"))
    pc_class = compile_and_save_blueprint(pc_bp, "BP_CastlePlayerController")

    gm_bp, _gm_class, gm_cdo = create_or_load_pure_blueprint(
        "/Game/MovingCastle/BP",
        "BP_CastleGameMode",
        "/Script/Moving_Castle.CastleGameMode",
    )
    gm_cdo.set_editor_property("player_controller_class", pc_class)
    gm_cdo.set_editor_property("runtime_assets", runtime_assets)
    gm_class = compile_and_save_blueprint(gm_bp, "BP_CastleGameMode")
    unreal.log("已保存 BP_CastlePlayerController 与 BP_CastleGameMode")
    return gm_class


def configure_sky_island_blueprints():
    """创建四个天空岛纯数据蓝图子类并登记到 DA_DirectorConfig.SkyIslandClasses。"""
    sky_dir = "/Game/MovingCastle/BP/SkyIslands"

    shop_bp, _, shop_cdo = create_or_load_pure_blueprint(sky_dir, "BP_ShopSkyIsland", "/Script/Moving_Castle.CastleShopSkyIsland")
    shop_cdo.set_editor_property("config_asset", load_asset_strict("/Game/MovingCastle/Data/SkyIslands/DA_ShopSkyIsland"))
    shop_class = compile_and_save_blueprint(shop_bp, "BP_ShopSkyIsland")

    gamble_bp, _, gamble_cdo = create_or_load_pure_blueprint(sky_dir, "BP_GambleSkyIsland", "/Script/Moving_Castle.CastleGambleSkyIsland")
    gamble_cdo.set_editor_property("config_asset", load_asset_strict("/Game/MovingCastle/Data/SkyIslands/DA_GambleSkyIsland"))
    gamble_cdo.set_editor_property("roulette_panel_class", load_class_strict("/Game/MovingCastle/UI/SkyIslands/Gamble/WBP_GambleRoulettePanel.WBP_GambleRoulettePanel_C"))
    gamble_class = compile_and_save_blueprint(gamble_bp, "BP_GambleSkyIsland")

    pinball_bp, _, pinball_cdo = create_or_load_pure_blueprint(sky_dir, "BP_PinballNPCSkyIsland", "/Script/Moving_Castle.CastlePinballNPCSkyIsland")
    pinball_cdo.set_editor_property("island_config", load_asset_strict("/Game/MovingCastle/Data/SkyIslands/DA_PinballNPCSkyIsland"))
    pinball_cdo.set_editor_property("status_widget_class", load_class_strict("/Game/MovingCastle/UI/SkyIslands/Pinball/WBP_PinballNPCStatus.WBP_PinballNPCStatus_C"))
    pinball_class = compile_and_save_blueprint(pinball_bp, "BP_PinballNPCSkyIsland")

    rest_bp, _, rest_cdo = create_or_load_pure_blueprint(sky_dir, "BP_RestSkyIsland", "/Script/Moving_Castle.CastleRestSkyIsland")
    rest_cdo.set_editor_property("config_asset", load_asset_strict("/Game/MovingCastle/Data/SkyIslands/DA_RestSkyIsland"))
    rest_class = compile_and_save_blueprint(rest_bp, "BP_RestSkyIsland")

    director_config = load_asset_strict("/Game/MovingCastle/Data/Director/DA_DirectorConfig")
    island_enum = unreal.CastleSkyIslandType
    director_config.set_editor_property("sky_island_classes", {
        island_enum.SHOP: shop_class,
        island_enum.GAMBLE: gamble_class,
        island_enum.NPC: pinball_class,
        island_enum.REST: rest_class,
    })
    require(unreal.EditorAssetLibrary.save_loaded_asset(director_config, False), "保存 DA_DirectorConfig 失败")
    unreal.log("已保存 4 个天空岛纯数据蓝图并更新 DA_DirectorConfig.SkyIslandClasses")


def configure_loading_screen_config():
    """修正 DA_LoadingScreenConfig：将 WBP_DirectorHUD 迁入强类型 GameplayPreloadClasses（_C）。"""
    loading_config = load_asset_strict("/Game/MovingCastle/UI/Loading/DA_LoadingScreenConfig")
    director_config = load_asset_strict("/Game/MovingCastle/Data/Director/DA_DirectorConfig")
    hud_class = load_class_strict("/Game/MovingCastle/UI/Director/WBP_DirectorHUD.WBP_DirectorHUD_C")
    loading_config.set_editor_property("gameplay_preload_assets", [unreal.SoftObjectPath(director_config.get_path_name())])
    loading_config.set_editor_property("gameplay_preload_classes", [hud_class])
    require(unreal.EditorAssetLibrary.save_loaded_asset(loading_config, False), "保存 DA_LoadingScreenConfig 失败")
    unreal.log("已更新 DA_LoadingScreenConfig 的 GameplayPreloadAssets 与 GameplayPreloadClasses")


def configure_castle_board_blueprint():
    """在 BP_CastleBoard 蓝图 CDO 上绑定 CombatData = DA_CastleCombat，消除运行时硬编码加载。"""
    board_bp = load_asset_strict("/Game/MovingCastle/BP/BP_CastleBoard")
    require(isinstance(board_bp, unreal.Blueprint), "BP_CastleBoard 不是 Blueprint")
    board_cdo = require(unreal.get_default_object(board_bp.generated_class()), "BP_CastleBoard 缺少 CDO")
    combat_data = load_asset_strict("/Game/MovingCastle/Data/DA_CastleCombat")
    board_cdo.set_editor_property("combat_data", combat_data)
    compile_and_save_blueprint(board_bp, "BP_CastleBoard")
    unreal.log("已更新 /Game/MovingCastle/BP/BP_CastleBoard.CombatData = DA_CastleCombat")
    return combat_data


def configure_maps(castle_gm_class, runtime_assets, combat_data):
    """在各玩法与测试地图的 WorldSettings 中配置原生 GameMode 引用链。"""
    level_sub = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    editor_sub = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    actor_sub = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    board_base_class = load_class_strict("/Script/Moving_Castle.CastleBoard")

    for map_path in (
        "/Game/MovingCastle/Maps/MainMap",
        "/Game/MovingCastle/Maps/TutorialMap",
        "/Game/MovingCastle/Maps/Test/TestMap1",
        "/Game/MovingCastle/Maps/Test/BuildingDefinitionsTest",
    ):
        require(level_sub.load_level(map_path), f"无法加载地图 {map_path}")
        world = require(editor_sub.get_editor_world(), f"无法获取地图世界 {map_path}")
        world.get_world_settings().set_editor_property("default_game_mode", castle_gm_class)
        # 检查关卡内已放置的棋盘实例，避免实例将 CombatData 覆盖为空导致引用断开。
        for actor in actor_sub.get_all_level_actors():
            if unreal.MathLibrary.class_is_child_of(actor.get_class(), board_base_class):
                if actor.get_editor_property("combat_data") is None:
                    actor.set_editor_property("combat_data", combat_data)
        require(unreal.EditorLoadingAndSavingUtils.save_map(world, map_path), f"保存地图失败: {map_path}")
        unreal.log(f"已更新地图 {map_path} -> DefaultGameMode = BP_CastleGameMode")

    # 检查 L_MassPatrolDemo 当前使用的 GameMode；若原本为通用 GameModeBase 则保留其通用控制器/Pawn，仅挂入 RuntimeAssets。
    patrol_demo_map = "/Game/MovingCastle/Maps/Test/L_MassPatrolDemo"
    require(level_sub.load_level(patrol_demo_map), f"无法加载地图 {patrol_demo_map}")
    world = require(editor_sub.get_editor_world(), f"无法获取地图世界 {patrol_demo_map}")
    current_gm = world.get_world_settings().get_editor_property("default_game_mode")
    unreal.log(f"L_MassPatrolDemo 原 DefaultGameMode = {current_gm.get_path_name() if current_gm else 'None'}")
    if current_gm is None or unreal.MathLibrary.class_is_child_of(current_gm, load_class_strict("/Script/Moving_Castle.CastleGameMode")):
        world.get_world_settings().set_editor_property("default_game_mode", castle_gm_class)
    else:
        # 巡逻演示地图使用通用 PlayerController / DefaultPawn / HUD，创建专属纯数据演示 GameMode 仅补充 RuntimeAssets。
        demo_bp, _, demo_cdo = create_or_load_pure_blueprint(
            "/Game/MovingCastle/BP",
            "BP_CastlePatrolDemoGameMode",
            "/Script/Moving_Castle.CastleGameMode",
        )
        demo_cdo.set_editor_property("player_controller_class", load_class_strict("/Script/Engine.PlayerController"))
        demo_cdo.set_editor_property("default_pawn_class", load_class_strict("/Script/Engine.DefaultPawn"))
        demo_cdo.set_editor_property("hud_class", load_class_strict("/Script/Engine.HUD"))
        demo_cdo.set_editor_property("runtime_assets", runtime_assets)
        demo_gm_class = compile_and_save_blueprint(demo_bp, "BP_CastlePatrolDemoGameMode")
        world.get_world_settings().set_editor_property("default_game_mode", demo_gm_class)
    require(unreal.EditorLoadingAndSavingUtils.save_map(world, patrol_demo_map), f"保存地图失败: {patrol_demo_map}")
    unreal.log(f"已更新地图 {patrol_demo_map} 的 DefaultGameMode")


def verify_reference_graph():
    """用引擎 AssetRegistry 递归遍历三张正式地图的硬+软依赖图，核实此前所有漏包资产均已纳入引用链。"""
    registry = unreal.AssetRegistryHelpers.get_asset_registry()
    roots = [
        "/Game/MovingCastle/Maps/StartMenu",
        "/Game/MovingCastle/Maps/MainMap",
        "/Game/MovingCastle/Maps/TutorialMap",
    ]
    visited = set(roots)
    queue = deque(roots)
    opts = unreal.AssetRegistryDependencyOptions(
        include_soft_package_references=True,
        include_hard_package_references=True,
        include_searchable_names=False,
        include_soft_management_references=False,
        include_hard_management_references=False,
    )
    while queue:
        pkg = queue.popleft()
        deps = registry.get_dependencies(pkg, opts) or []
        for dep in deps:
            dep_str = str(dep)
            if dep_str.startswith("/Game/") and dep_str not in visited:
                visited.add(dep_str)
                queue.append(dep_str)

    expected_packages = [
        "/Game/MovingCastle/Data/DA_CastleRuntimeAssets",
        "/Game/MovingCastle/BP/BP_CastleGameMode",
        "/Game/MovingCastle/BP/BP_CastlePlayerController",
        "/Game/MovingCastle/BP/SkyIslands/BP_ShopSkyIsland",
        "/Game/MovingCastle/BP/SkyIslands/BP_GambleSkyIsland",
        "/Game/MovingCastle/BP/SkyIslands/BP_PinballNPCSkyIsland",
        "/Game/MovingCastle/BP/SkyIslands/BP_RestSkyIsland",
        "/Game/MovingCastle/Data/Director/DA_DirectorConfig",
        "/Game/MovingCastle/UI/Director/WBP_DirectorHUD",
        "/Game/MovingCastle/Data/DA_CastleCombat",
        "/Game/MovingCastle/UI/Items/WBP_TempBuildBar",
        "/Game/MovingCastle/UI/Items/WBP_BadgeBar",
        "/Game/MovingCastle/UI/Items/WBP_BadgeReplaceModal",
        "/Game/MovingCastle/UI/Common/WBP_ControlSettings",
        "/Game/MovingCastle/UI/Common/WBP_BuildingDemolishMenu",
        "/Game/MovingCastle/UI/Dialogue/WBP_CastleDialogue",
        "/Game/MovingCastle/Data/Tutorial/DA_CastleGuideEntries",
        "/Game/MovingCastle/UI/Dialogue/WBP_CastleGuidePopup",
        "/Game/MovingCastle/UI/Dialogue/WBP_CastleGuideBook",
        "/Game/MovingCastle/Rendering/PostProcess/M_PP_HoverOutline",
        "/Game/MovingCastle/FX/Navigation/MI_CastlePatrolLine",
        "/Game/PathTracer/Meshes/SM_Cylinder_Line",
        "/Game/MovingCastle/Data/SkyIslands/DA_ShopSkyIsland",
        "/Game/MovingCastle/Data/SkyIslands/DA_GambleSkyIsland",
        "/Game/MovingCastle/Data/SkyIslands/DA_PinballNPCSkyIsland",
        "/Game/MovingCastle/Data/SkyIslands/DA_RestSkyIsland",
        "/Game/MovingCastle/UI/SkyIslands/Gamble/WBP_GambleRoulettePanel",
        "/Game/MovingCastle/UI/SkyIslands/Pinball/WBP_PinballNPCStatus",
        "/Game/MovingCastle/Data/Items/Badges/DA_Badge_01_FirepowerCard",
        "/Game/MovingCastle/Model/Items/RoomPack/SM_RoomPack",
    ]
    missing = [pkg for pkg in expected_packages if pkg not in visited]
    items_count = sum(1 for pkg in visited if pkg.startswith("/Game/MovingCastle/Data/Items/"))
    unreal.log(f"三张正式地图原生引用图总计触达 /Game/ 包数={len(visited)}，其中 Data/Items={items_count}")
    require(not missing, f"以下资产未进入正式地图原生引用链: {missing}")
    unreal.log("引用链全量核验通过：所有预期运行时资产均已可从正式地图原生引用图触达。")


def main():
    runtime_assets = configure_runtime_assets_data_asset()
    castle_gm_class = configure_controller_and_gamemode(runtime_assets)
    configure_sky_island_blueprints()
    configure_loading_screen_config()
    combat_data = configure_castle_board_blueprint()
    configure_maps(castle_gm_class, runtime_assets, combat_data)
    verify_reference_graph()


if __name__ == "__main__":
    main()
