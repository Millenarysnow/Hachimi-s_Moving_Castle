"""生成共用晴空材质，按相同配置同步正式关卡的固定白天环境。"""

import argparse

import unreal as ue


TARGET_MAPS = ('/Game/MovingCastle/Maps/MainMap', '/Game/MovingCastle/Maps/TutorialMap')
SKY = '/Game/MovingCastle/Rendering/Sky'
OUTLINE = '/Game/MovingCastle/Rendering/PostProcess/MI_PP_StylizedOutline'
CLOUD = '/AerialCloudscape/Materials/MI_AerialCloudscape'
# 天空材质、雾和远景地表在线性空间共用此端点，地平线下保持同一色相。
HORIZON = ue.LinearColor(0.38, 0.73, 1.00, 1.0)
# 曝光后的地平线雾色接近远云的亮缘，保留少量蓝色与上方天空连续过渡。
HORIZON_MIST = ue.LinearColor(1.08, 1.23, 1.37, 1.0)
SUN_ROTATION = ue.Rotator(pitch=-50.0, yaw=207.0, roll=0.0)
ASSETS = ue.EditorAssetLibrary
EDIT = ue.MaterialEditingLibrary

# 原生大气和体积云的物理配置由正式主关定标。复制明确的渲染字段，不引用另一个关卡内的 Actor。
ATMOSPHERE_PROPERTIES = (
    'transform_mode', 'bottom_radius', 'ground_albedo', 'atmosphere_height', 'multi_scattering_factor',
    'trace_sample_count_scale', 'rayleigh_scattering_scale', 'rayleigh_scattering', 'rayleigh_exponential_distribution',
    'mie_scattering_scale', 'mie_scattering', 'mie_absorption_scale', 'mie_absorption', 'mie_anisotropy',
    'mie_exponential_distribution', 'other_absorption_scale', 'other_absorption', 'other_tent_distribution', 'sky_luminance_factor',
    'sky_and_aerial_perspective_luminance_factor', 'aerial_pespective_view_distance_scale', 'height_fog_contribution',
    'transmittance_min_light_elevation_angle', 'aerial_perspective_start_depth',
)
CLOUD_PROPERTIES = (
    'layer_bottom_altitude', 'layer_height', 'tracing_start_max_distance', 'tracing_start_distance_from_camera',
    'tracing_max_distance_mode', 'tracing_max_distance', 'planet_radius', 'ground_albedo',
    'use_per_sample_atmospheric_light_transmittance', 'sky_light_cloud_bottom_occlusion', 'view_sample_count_scale',
    'reflection_view_sample_count_scale_value', 'shadow_view_sample_count_scale',
    'shadow_reflection_view_sample_count_scale_value', 'shadow_tracing_distance', 'stop_tracing_transmittance_threshold',
    'aerial_pespective_rayleigh_scattering_start_distance', 'aerial_pespective_rayleigh_scattering_fade_distance',
    'aerial_pespective_mie_scattering_start_distance', 'aerial_pespective_mie_scattering_fade_distance',
)


def require(value, message):
    """制作过程中遇到缺失对象或失败接线，保留出错位置并终止。"""
    if not value:
        raise RuntimeError(message)
    return value


def get_or_create(path, kind, factory):
    """按固定包名重做项目自有材质，现有资产保持对象身份。"""
    if ASSETS.does_asset_exist(path):
        asset = ASSETS.load_asset(path)
    else:
        folder, name = path.rsplit('/', 1)
        asset = ue.AssetToolsHelpers.get_asset_tools().create_asset(name, folder, kind, factory())
    require(isinstance(asset, kind), f'{path} 无法创建或加载为 {kind.__name__}')
    return asset


def make_sky():
    """按相机射线仰角定义画面，让天空颜色不随玩家在城堡周围移动。"""
    material = get_or_create(f'{SKY}/M_StylizedSkyDome', ue.Material, ue.MaterialFactoryNew)
    for expression in list(EDIT.get_material_expressions(material)):
        EDIT.delete_material_expression(material, expression)
    require(EDIT.get_num_material_expressions(material) == 0, f'{material.get_path_name()} 仍有旧节点')
    material.set_editor_properties(dict(shading_model=ue.MaterialShadingModel.MSM_UNLIT,
                                        two_sided=True, is_sky=True))
    camera = EDIT.create_material_expression(material, ue.MaterialExpressionCameraVectorWS, -740, -160)
    bindings = {'CameraVector': require(camera, '天空材质缺少相机方向')}
    for index, (name, value) in enumerate((
        ('HorizonColor', HORIZON),
        ('MidSkyColor', ue.LinearColor(0.19, 0.48, 0.89, 1.0)),
        ('ZenithColor', ue.LinearColor(0.08, 0.29, 0.66, 1.0)),
        ('SunColor', ue.LinearColor(1.48, 1.26, 0.99, 1.0)),
        ('HorizonMistColor', HORIZON_MIST),
    )):
        parameter = require(EDIT.create_material_expression(material, ue.MaterialExpressionVectorParameter,
                                                            -740, index * 145), f'无法建立 {name}')
        parameter.set_editor_properties(dict(parameter_name=name, default_value=value))
        bindings[name] = parameter
    # 宽度为归一化视线的 Z 分量，强度只控制该窄带的颜色混合。
    for index, (name, value) in enumerate((('HorizonMistWidth', 0.15), ('HorizonMistStrength', 0.91))):
        parameter = require(EDIT.create_material_expression(material, ue.MaterialExpressionScalarParameter,
                                                            -740, 725 + index * 145), f'无法建立 {name}')
        parameter.set_editor_properties(dict(parameter_name=name, default_value=value))
        bindings[name] = parameter
    direction = require(EDIT.create_material_expression(material, ue.MaterialExpressionSkyAtmosphereLightDirection,
                                                        -740, 1015), '无法读取大气零号太阳光方向')
    bindings['SunDirection'] = direction
    inputs = []
    for name in bindings:
        pin = ue.CustomInput()
        pin.set_editor_property('input_name', name)
        inputs.append(pin)
    shader = require(EDIT.create_material_expression(material, ue.MaterialExpressionCustom, -290, 0),
                     '无法建立天空材质色带节点')
    shader.set_editor_properties(dict(description='晴空渐变、地平线雾带与固定日轮',
                                      output_type=ue.CustomMaterialOutputType.CMOT_FLOAT3,
                                      inputs=inputs,
                                      code='''
const float3 View = -normalize(CameraVector);
// 地平线附近很快过渡到中天蓝，浅蓝端点同时承接远景地表和雾。
const float3 Gradient = lerp(lerp(HorizonColor.rgb, MidSkyColor.rgb, smoothstep(0.0, 0.28, View.z)),
                             ZenithColor.rgb, smoothstep(0.24, 0.98, View.z));
// 只混合天空球上的地平线窄带。垂直穿过云隙的视线保持原有地貌透射。
const float Mist = HorizonMistStrength * (1.0 - smoothstep(0.0, HorizonMistWidth, abs(View.z)));
const float3 Sky = lerp(Gradient, HorizonMistColor.rgb, Mist);
const float Sun = smoothstep(0.99956, 0.99967, dot(View, normalize(SunDirection)));
return lerp(Sky, SunColor.rgb, Sun);
'''))
    for name, source in bindings.items():
        require(EDIT.connect_material_expressions(source, '', shader, name), f'天空参数接线失败：{name}')
    require(EDIT.connect_material_property(shader, '', ue.MaterialProperty.MP_EMISSIVE_COLOR), '天空输出接线失败')
    errors = EDIT.recompile_material(material)
    require(not errors, f'{material.get_path_name()} 编译失败：{errors}')
    instance = get_or_create(f'{SKY}/MI_StylizedSkyDome', ue.MaterialInstanceConstant, ue.MaterialInstanceConstantFactoryNew)
    EDIT.set_material_instance_parent(instance, material)
    for asset in (material, instance):
        require(ASSETS.save_loaded_asset(asset, False), f'无法保存 {asset.get_path_name()}')
    return instance


def configure_postprocess(volume, outline):
    """从固定配置重建无界曝光体积，使两图的混合权重和描边一致。"""
    settings = ue.PostProcessSettings()
    values = dict(auto_exposure_method=ue.AutoExposureMethod.AEM_MANUAL,
                  auto_exposure_apply_physical_camera_exposure=False, auto_exposure_bias=0.0,
                  local_exposure_highlight_contrast_scale=1.0, local_exposure_shadow_contrast_scale=1.0,
                  local_exposure_detail_strength=1.0, tone_curve_amount=0.8, film_slope=0.78,
                  film_toe=0.46, film_shoulder=0.31, expand_gamut=0.0, vignette_intensity=0.0,
                  depth_of_field_enabled=False, motion_blur_amount=0.0, scene_fringe_intensity=0.0,
                  lens_flare_intensity=0.0, bloom_intensity=0.23, bloom_threshold=2.0,
                  ambient_occlusion_intensity=0.27, ambient_occlusion_radius=42.0,
                  ambient_occlusion_radius_in_ws=True, ambient_occlusion_quality=50.0)
    for name, value in values.items():
        settings.set_editor_property(f'override_{name}', True)
        settings.set_editor_property(name, value)
    volume.set_editor_properties(dict(enabled=True, unbound=True, priority=0.0, blend_weight=1.0, settings=settings))
    volume.add_or_update_blendable(outline, 1.0)


def read_scene(map_path, levels, actors):
    """核对每张关卡已部署的原生环境与本关卡内的云驱动引用。"""
    require(levels.load_level(map_path), f'无法打开 {map_path}')
    scene = actors.get_all_level_actors()

    def unique(items, name):
        require(len(items) == 1, f'{map_path} 必须有唯一 {name}，实际数量 {len(items)}')
        return items[0]

    weather = [actor for actor in scene if actor.get_class().get_name() == 'BP_StylizedWeather_fix_C']
    require(len(weather) <= 1, f'{map_path} 含多个旧天气蓝图')
    atmosphere = unique([actor for actor in scene if isinstance(actor, ue.SkyAtmosphere)], '原生大气')
    cloud = unique([actor for actor in scene if isinstance(actor, ue.VolumetricCloud)], '原生体积云')
    terrain = unique([actor for actor in scene if actor.get_class().get_name() == 'AerialTerrainBackdrop'], '远景地表')
    driver = unique([actor for actor in scene if actor.get_class().get_name() == 'AerialCloudscape'], '云海驱动')
    require(driver.get_editor_property('travel_source') == terrain, f'{driver.get_path_name()} 未绑定本图地表')
    require(driver.get_editor_property('cloud_layer') == cloud, f'{driver.get_path_name()} 未绑定本图原生体积云')
    atmosphere_component = unique(atmosphere.get_components_by_class(ue.SkyAtmosphereComponent), '大气组件')
    cloud_component = unique(cloud.get_components_by_class(ue.VolumetricCloudComponent), '体积云组件')
    return scene, weather, atmosphere_component, cloud_component, terrain


def snapshot_properties(component, names):
    """值结构体必须自有内存，切图后 UE 会释放源组件里的颜色等数据。"""
    snapshot = {}
    for name in names:
        value = component.get_editor_property(name)
        snapshot[name] = value.copy() if isinstance(value, ue.StructBase) else value
    return snapshot


def sync_map(map_path, levels, actors, shared, sky, outline, cloud_material, sphere):
    """仅更新环境 Actor，保留目标地图的导演、棋盘和导航等玩法内容。"""
    scene, weather, atmosphere, cloud, terrain = read_scene(map_path, levels, actors)
    origin = ue.Vector()
    zero_rotation = ue.Rotator()

    def place(kind, label, position, orientation):
        """重复执行时重用同名 Actor，拒绝标签冲突和叠加的同类灯光或体积。"""
        same_type = [actor for actor in scene if isinstance(actor, kind)]
        matching = [actor for actor in scene if actor.get_actor_label() == label]
        require(len(matching) <= 1 and all(isinstance(actor, kind) for actor in matching),
                f'{map_path} 存在冲突的 {label} 标签')
        require(kind == ue.StaticMeshActor or len(same_type) == len(matching),
                f'{map_path} 存在冲突的 {kind.__name__}，请核对 {label}')
        if matching:
            actor = matching[0]
            if kind == ue.StaticMeshActor:
                actor.static_mesh_component.set_mobility(ue.ComponentMobility.MOVABLE)
            actor.set_actor_location(position, False, False)
            actor.set_actor_rotation(orientation, False)
        else:
            actor = require(actors.spawn_actor_from_class(kind, position, orientation), f'{map_path} 无法放置 {label}')
        actor.set_actor_label(label)
        return actor

    atmosphere.set_editor_properties(shared['atmosphere'])
    atmosphere.get_owner().set_actor_transform(shared['atmosphere_transform'], False, False)
    cloud.set_editor_properties(shared['cloud'])
    cloud.set_editor_property('material', cloud_material)

    sun = place(ue.DirectionalLight, 'Stylized Sun', origin, SUN_ROTATION).light_component
    # 太阳朝向固定；Movable 是关闭烘焙照明时给建筑、Mass、VSM 和云提供实时光照的模式。
    sun.set_mobility(ue.ComponentMobility.MOVABLE)
    sun.set_editor_properties(dict(intensity=4.15, light_color=ue.Color(255, 249, 238, 255),
                                   light_source_angle=0.15, contact_shadow_length=0.0,
                                   atmosphere_sun_light=True, atmosphere_sun_light_index=0, cast_cloud_shadows=False,
                                   # 单独定标体积云的太阳散射，实体继续使用灰板定标的直射光。
                                   cloud_scattered_luminance_scale=ue.LinearColor(3.83, 3.81, 3.76, 1.0)))
    sun.set_transmission(False)

    dome = place(ue.StaticMeshActor, 'Stylized Sky Dome', origin, zero_rotation)
    shell = dome.static_mesh_component
    shell.set_mobility(ue.ComponentMobility.MOVABLE)
    if shell.get_editor_property('static_mesh') != sphere:
        require(shell.set_static_mesh(sphere), f'{dome.get_path_name()} 无法赋给天空网格')
    dome.set_actor_scale3d(ue.Vector(140000.0, 140000.0, 140000.0))
    # 碰撞配置名随关卡序列化。仅设置当前 BodyInstance 的状态会在 PIE 重载网格后恢复默认预设。
    shell.set_collision_profile_name('NoCollision')
    shell.set_collision_enabled(ue.CollisionEnabled.NO_COLLISION)
    shell.set_editor_property('generate_overlap_events', False)
    shell.set_editor_properties(dict(cast_shadow=False, can_ever_affect_navigation=False))
    shell.set_material(0, sky)
    shell.set_mobility(ue.ComponentMobility.STATIC)

    skylight = place(ue.SkyLight, 'Stylized Sky Light', origin, zero_rotation).light_component
    skylight.set_mobility(ue.ComponentMobility.MOVABLE)
    skylight.set_editor_properties(dict(intensity=0.64, light_color=ue.Color(224, 239, 255, 255),
                                       real_time_capture=False, lower_hemisphere_is_black=True,
                                       lower_hemisphere_color=ue.LinearColor(0.31, 0.43, 0.60, 1.0)))

    fog = place(ue.ExponentialHeightFog, 'Stylized Horizon Fog', ue.Vector(0, 0, -18000), zero_rotation).component
    # 高度雾只给远景补少量空气感，地平线窄带由天空材质承担，俯视地貌保持对比。
    fog.set_editor_properties(dict(fog_density=0.009, fog_height_falloff=0.30,
                                   fog_inscattering_luminance=HORIZON, start_distance=180000.0,
                                   fog_max_opacity=0.06, enable_volumetric_fog=False))
    # 地表使用作者提供的远端天空颜色和相同的固定太阳方向，插件无需引用关卡资源。
    terrain.set_editor_properties(dict(haze_color=HORIZON,
                                       sun_direction=ue.MathLibrary.get_forward_vector(SUN_ROTATION) * -1.0))
    configure_postprocess(place(ue.PostProcessVolume, 'Stylized Exposure', origin, zero_rotation), outline)
    for actor in weather:
        require(actors.destroy_actor(actor), f'{map_path} 无法删除旧天气 {actor.get_path_name()}')
    skylight.recapture_sky()
    require(levels.save_current_level(), f'无法保存 {map_path}')
    ue.log(f'STYLIZED_ENVIRONMENT {map_path} 已保存')


def author_environment(target_maps=TARGET_MAPS):
    """预检必要资产和原生环境，再写入两图或明确指定的单图。"""
    levels = ue.get_editor_subsystem(ue.LevelEditorSubsystem)
    actors = ue.get_editor_subsystem(ue.EditorActorSubsystem)
    require(not levels.is_in_play_in_editor(), '需先退出 PIE 再同步渲染环境')
    require(target_maps and all(path in TARGET_MAPS for path in target_maps), f'不支持的目标关卡：{target_maps}')

    outline = ASSETS.load_asset(OUTLINE)
    require(isinstance(outline, ue.MaterialInstanceConstant), f'缺少正式描边实例 {OUTLINE}')
    cloud_material = ASSETS.load_asset(CLOUD)
    require(isinstance(cloud_material, ue.MaterialInstanceConstant), f'缺少正式云海实例 {CLOUD}')
    sphere = ASSETS.load_asset('/Engine/BasicShapes/Sphere')
    require(isinstance(sphere, ue.StaticMesh), '缺少 /Engine/BasicShapes/Sphere 天空球网格')

    _, _, atmosphere, cloud, _ = read_scene(TARGET_MAPS[0], levels, actors)
    shared = {
        'atmosphere': snapshot_properties(atmosphere, ATMOSPHERE_PROPERTIES),
        'atmosphere_transform': atmosphere.get_owner().get_actor_transform(),
        'cloud': snapshot_properties(cloud, CLOUD_PROPERTIES),
    }
    # 追踪起点和视点距离上限均须覆盖完整淡出，防止引擎先于材质截断地平线。
    # 运行时云海驱动读取这些参数生成动态材质。缺项时拒绝将无效实例写入任何地图。
    for names, required in (
        (EDIT.get_scalar_parameter_names(cloud_material),
         ('CloudPeriodKm', 'CloudExtinction', 'CloudFadeStartKm', 'CloudFadeEndKm', 'CloudBandLower', 'CloudBandUpper')),
        (EDIT.get_vector_parameter_names(cloud_material), ('CloudTravelPhase', 'CloudSunlitTint', 'CloudInteriorTint')),
        (EDIT.get_texture_parameter_names(cloud_material), ('CloudCoverage', 'CloudShape')),
    ):
        for name in required:
            require(ue.Name(name) in names, f'{CLOUD} 缺少 {name}')
    fade_end = EDIT.get_material_instance_scalar_parameter_value(cloud_material, 'CloudFadeEndKm')
    require(0.0 < fade_end < shared['cloud']['tracing_start_max_distance']
            and fade_end < shared['cloud']['tracing_max_distance']
            and shared['cloud']['tracing_max_distance_mode'] == ue.VolumetricCloudTracingMaxDistanceMode.DISTANCE_FROM_POINT_OF_VIEW,
            f"{TARGET_MAPS[0]} 的体积云追踪未覆盖 {CLOUD} 的淡出范围")
    for path in target_maps:
        if path != TARGET_MAPS[0]:
            read_scene(path, levels, actors)
    sky = make_sky()
    for path in target_maps:
        sync_map(path, levels, actors, shared, sky, outline, cloud_material, sphere)


if __name__ == '__main__':
    # 编辑器 Python 控制台可传 `--map TutorialMap` 调试单图，仍使用正式主关的原生追踪配置。
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--map', choices=[path.rsplit('/', 1)[1] for path in TARGET_MAPS])
    options = parser.parse_args()
    author_environment(tuple(path for path in TARGET_MAPS if options.map is None or path.endswith('/' + options.map)))
