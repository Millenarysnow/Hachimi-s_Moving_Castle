#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "CastleMenuController.generated.h"

class SCastleStartMenu;
enum class ECastleControlMode : uint8;
enum class ECastleMenuAction : uint8 { Tutorial, Play, Quit };

/** 跨地图保留本次运行的首次选择状态，随 GameInstance 销毁。 */
UCLASS()
class UCastleMenuSessionSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()
public:
	bool bHasChosenControlModeThisSession = false;
};

/** 菜单地图单独指定此模式，使正式图和教程继续使用各自的 Pawn、HUD 与输入。 */
UCLASS()
class ACastleMenuGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	ACastleMenuGameMode();
};

/** 管理本地菜单与模式选择。跨图时由 GameInstance 接续加载遮罩。 */
UCLASS()
class ACastleMenuController : public APlayerController
{
	GENERATED_BODY()
public:
	ACastleMenuController();
	FReply Choose(ECastleMenuAction Action);
	FReply ConfirmControlMode(ECastleControlMode Mode);
	FReply CancelControlMode();
	bool IsMenuReady() const;
protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
	friend class FCastleStartMenuSessionTest;
#if WITH_DEV_AUTOMATION_TESTS
	/** 供 PIE 测试用实际布局坐标和焦点向 Slate 发送输入。 */
	TSharedPtr<SWidget> GetPlayButtonForAutomation() const;
	TSharedPtr<SWidget> GetModeButtonForAutomation(ECastleControlMode Mode) const;
	TSharedPtr<SWidget> GetModeReturnForAutomation() const;
#endif
	/** 卡片选择与已确认玩家共用地图包校验和单次旅行门控。 */
	FReply TravelTo(FName Map, TOptional<ECastleControlMode> NewMode = {});
	void FocusMenuWidget(const TSharedPtr<SWidget>& Widget);
	void Report(const FString& Error);
	void TravelFailed(const FString& Detail);
	TSharedPtr<SCastleStartMenu> Menu;
	bool bLeaving = false;
	bool bModeSelectionOpen = false;
};
