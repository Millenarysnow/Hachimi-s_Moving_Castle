// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "CastleRuntimeAssetsDataAsset.generated.h"

class UCastleDialogueWidget;
class UCastleDirectorConfigDataAsset;
class UCastleGuideBookWidget;
class UCastleGuideDataAsset;
class UCastleGuidePopupWidget;
class UMaterialInterface;
class UStaticMesh;
class UWorld;

/**
 * 玩法世界全局共享资产配置表。
 *
 * 由 BP_CastleGameMode 硬引用并随地图进入引擎原生 Cook 引用链，
 * 避免世界子系统与游戏实例子系统在运行时通过硬编码路径字符串或 INI 加载资产。
 */
UCLASS(BlueprintType)
class MOVING_CASTLE_API UCastleRuntimeAssetsDataAsset : public UDataAsset
{
	GENERATED_BODY()

public:
	/** 正式局导演总配置；使关卡引用链直接覆盖导演及其全部天空岛蓝图与子资产。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "导演")
	TObjectPtr<UCastleDirectorConfigDataAsset> DirectorConfig;

	/** 对话子系统使用的正式对话 WBP 类。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "对话与图鉴")
	TSubclassOf<UCastleDialogueWidget> DialogueWidgetClass;

	/** 图文百科词条数据资产。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "对话与图鉴")
	TObjectPtr<UCastleGuideDataAsset> GuideData;

	/** 首次解锁词条弹出的图文百科弹窗 WBP 类。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "对话与图鉴")
	TSubclassOf<UCastleGuidePopupWidget> GuidePopupWidgetClass;

	/** 玩家主动打开的图文百科书册 WBP 类。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "对话与图鉴")
	TSubclassOf<UCastleGuideBookWidget> GuideBookWidgetClass;

	/** 悬停高亮子系统挂入无界后处理体积的描边材质。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "渲染与导航")
	TObjectPtr<UMaterialInterface> HoverOutlineMaterial;

	/** 巡逻路径可视化使用的样条圆柱静态网格。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "渲染与导航")
	TObjectPtr<UStaticMesh> PatrolLineMesh;

	/** 巡逻路径可视化使用的虚线流动材质。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "渲染与导航")
	TObjectPtr<UMaterialInterface> PatrolLineMaterial;

	/** 玩法与教程界面左下角“回到主菜单”按钮跳转的目标主菜单地图。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "流程")
	TSoftObjectPtr<UWorld> MainMenuMap;

	/** 核对所有必需强引用是否完整有效；缺失时写明资产名与具体字段，不提供替代资源。 */
	bool Validate(FText& OutReason) const;
};
