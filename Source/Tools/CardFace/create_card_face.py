"""在 UE 编辑器中生成商店卡牌的 UMG 材质；不会重写其它资产。"""
from pathlib import Path

import unreal


MATERIAL_FOLDER = "/Game/MovingCastle/UI/Cards"
MATERIAL_NAME = "M_CastleCardFace"
MATERIAL_PATH = f"{MATERIAL_FOLDER}/{MATERIAL_NAME}"


def require(result, message):
    """引擎接口返回失败时停止，不留下一张可保存但接线不完整的材质。"""
    if not result:
        raise RuntimeError(message)
    return result


def create_face():
    """把可审查的 HLSL 源码、纹理口和透明确立成单个 UI 材质资产。"""
    editing = unreal.MaterialEditingLibrary
    assets = unreal.EditorAssetLibrary
    # 节点图由本工具维护。已有资产时复用节点，避免删除仍被编辑器引用的表达式。
    exists = assets.does_asset_exist(MATERIAL_PATH)
    if exists:
        material = require(assets.load_asset(MATERIAL_PATH), f"无法加载卡面材质 {MATERIAL_PATH}")
        require(isinstance(material, unreal.Material), f"{MATERIAL_PATH} 不是 Material")
    else:
        material = require(
            unreal.AssetToolsHelpers.get_asset_tools().create_asset(
                MATERIAL_NAME, MATERIAL_FOLDER, unreal.Material, unreal.MaterialFactoryNew()),
            f"无法创建卡面材质 {MATERIAL_PATH}")
    material.set_editor_property("material_domain", unreal.MaterialDomain.MD_UI)
    material.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)

    def node(kind, x, y):
        return require(editing.create_material_expression(material, kind, x, y), f"创建节点失败：{kind}")

    # 已生成的卡面只有一个自定义节点。直接更新它和新增参数，其余输出仍接在原自定义节点。
    if exists:
        # 先打开作者材质，保证 EditorOnlyData 的表达式和节点连线已载入。
        editors = unreal.get_editor_subsystem(unreal.AssetEditorSubsystem)
        require(editors.open_editor_for_assets([material]), f"无法打开卡面材质图 {MATERIAL_PATH}")
        expressions = editing.get_material_expressions(material)
        outputs = (unreal.MaterialProperty.MP_EMISSIVE_COLOR, unreal.MaterialProperty.MP_OPACITY)
        sources = []
        for output in outputs:
            mask = require(editing.get_material_property_input_node(material, output), f"卡面缺少输出 {output}")
            inputs = editing.get_inputs_for_material_expression(material, mask)
            require(len(inputs) == 1 and inputs[0] and inputs[0].get_class().get_name() == "MaterialExpressionCustom",
                    f"卡面输出 {output} 必须由 Custom 节点经通道遮罩驱动")
            sources.append(inputs[0])
        face = sources[0]
        require(face == sources[1], f"{MATERIAL_PATH} 的颜色和透明度必须由同一个卡面 Custom 节点生成")
        rarity_nodes = [expression for expression in expressions
                        if isinstance(expression, unreal.MaterialExpressionVectorParameter)
                        and str(expression.get_editor_property("parameter_name")) == "RarityColor"]
        require(len(rarity_nodes) <= 1, f"{MATERIAL_PATH} 含有重复 RarityColor 节点")
        rarity = rarity_nodes[0] if rarity_nodes else make_rarity_parameter(node)
        pins = list(face.get_editor_property("inputs"))
        names = [str(pin.get_editor_property("input_name")) for pin in pins]
        require(set(names) in ({"UV", "CardTint", "CardState", "Portrait"},
                              {"UV", "CardTint", "CardState", "Portrait", "RarityColor"}),
                f"{MATERIAL_PATH} 的 Custom 输入与卡面接口不一致")
        if "RarityColor" not in names:
            pin = unreal.CustomInput()
            pin.set_editor_property("input_name", "RarityColor")
            pins.append(pin)
            face.set_editor_property("inputs", pins)
        require(editing.connect_material_expressions(rarity, "RGBA", face, "RarityColor"), "卡面稀有度接线失败")
        update_source_and_save(editing, assets, material, face)
        return

    uv = node(unreal.MaterialExpressionTextureCoordinate, -720, -150)
    tint = node(unreal.MaterialExpressionVectorParameter, -720, -40)
    tint.set_editor_property("parameter_name", "CardTint")
    tint.set_editor_property("default_value", unreal.LinearColor(0.02, 0.19, 0.50, 1.0))
    state = node(unreal.MaterialExpressionVectorParameter, -720, 140)
    state.set_editor_property("parameter_name", "CardState")
    state.set_editor_property("default_value", unreal.LinearColor(0.0, 0.0, 0.0, 0.0))
    rarity = make_rarity_parameter(node)
    portrait = node(unreal.MaterialExpressionTextureObjectParameter, -720, 320)
    portrait.set_editor_property("parameter_name", "Portrait")
    # 仅供材质编译的纹理类型样本；运行时未提交成像前明确关闭建筑层，不展示此纹理。
    sampler_type_template = require(assets.load_asset("/Engine/EngineResources/WhiteSquareTexture"),
                                    "无法加载卡面材质所需的引擎纹理类型样本")
    portrait.set_editor_property("texture", sampler_type_template)
    portrait.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    face = node(unreal.MaterialExpressionCustom, -360, 0)
    face.set_editor_property("description", "独立卡窗：远景、透明建筑、前景与受遮罩约束的箔光")
    face.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT4)
    bindings = (("UV", uv, ""), ("CardTint", tint, ""), ("CardState", state, "RGBA"),
                ("RarityColor", rarity, "RGBA"), ("Portrait", portrait, ""))
    pins = []
    for name, _, _ in bindings:
        pin = unreal.CustomInput()
        pin.set_editor_property("input_name", name)
        pins.append(pin)
    face.set_editor_property("inputs", pins)
    for name, expression, output in bindings:
        require(editing.connect_material_expressions(expression, output, face, name), f"卡面参数接线失败：{name}")

    rgb = node(unreal.MaterialExpressionComponentMask, -130, -60)
    alpha = node(unreal.MaterialExpressionComponentMask, -130, 100)
    for mask, channels, prop in ((rgb, "rgb", unreal.MaterialProperty.MP_EMISSIVE_COLOR),
                                 (alpha, "a", unreal.MaterialProperty.MP_OPACITY)):
        for channel in "rgba":
            mask.set_editor_property(channel, channel in channels)
        require(editing.connect_material_expressions(face, "", mask, ""), "卡面输出遮罩接线失败")
        require(editing.connect_material_property(mask, "", prop), f"卡面输出接线失败：{prop}")
    update_source_and_save(editing, assets, material, face)


def make_rarity_parameter(node):
    """RGB 提供稀有度色，A 控制外框和角标框显隐。"""
    rarity = node(unreal.MaterialExpressionVectorParameter, -720, 230)
    rarity.set_editor_property("parameter_name", "RarityColor")
    rarity.set_editor_property("default_value", unreal.LinearColor(0.0, 0.0, 0.0, 0.0))
    return rarity


def update_source_and_save(editing, assets, material, face):
    """接线完成后编译和保存指定卡面，保留原对象路径。"""
    face.set_editor_property("code", Path(__file__).with_name("CastleCardFace.hlsl").read_text(encoding="utf-8-sig"))
    editing.recompile_material(material)
    require(assets.save_loaded_asset(material, False), f"无法保存卡面材质 {MATERIAL_PATH}")
    unreal.log(f"CASTLE_CARD_FACE_SAVED {MATERIAL_PATH}")


create_face()
