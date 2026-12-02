#pragma once

#include "Commandlets/Commandlet.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "CastleFortressUIPublisher.generated.h"

#if WITH_EDITOR
/** 教程配置重新生成时复用正式弹窗布局，返回编译后的类。 */
UClass* PublishCastleFortressTutorialPopup(FName Name);
#endif

/** 堡垒界面的资产发布入口，供托管编辑器的 Python 调用。 */
UCLASS()
class UCastleFortressUIPublisherLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** 只发布生产对话蓝图，保留所有剧本和其他弹窗资产。 */
	UFUNCTION(BlueprintCallable, Category = "MovingCastle|EditorUI")
	static bool PublishDialogueWidget();

	/** 单独发布万能卡选择器，避免迁移时保存其他界面资产。 */
	UFUNCTION(BlueprintCallable, Category = "MovingCastle|EditorUI")
	static bool PublishWildcardRoomPicker();

	/** 重新构建、编译与保存普通和教程的两个奖励面板。 */
	UFUNCTION(BlueprintCallable, Category = "MovingCastle|EditorUI")
	static bool PublishGoldRewardWidgets();

	/** 重新构建、编译与保存左下角五页操作手册蓝图 WBP_CastleGuideBook。 */
	UFUNCTION(BlueprintCallable, Category = "MovingCastle|EditorUI")
	static bool PublishControlsHandbookWidget();
};

/** 离线生成正式弹窗资产的编辑器入口，玩法蓝图不调用此工具。 */
UCLASS()
class UCastleFortressUIPublisherCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	/** 验证纹理并编译全部十一套 Widget Blueprint 后保存。 */
	virtual int32 Main(const FString& Params) override;
};
