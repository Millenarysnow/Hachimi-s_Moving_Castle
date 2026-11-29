#pragma once

#include "CoreMinimal.h"
#include "Castle/Input/CastleControlMode.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "CastleGuideSubsystem.generated.h"

class ACastlePlayerController;
class UCastleGuideBookWidget;
class UCastleGuideDataAsset;
class UCastleGuidePopupWidget;
class UCastleRuntimeAssetsDataAsset;

DECLARE_MULTICAST_DELEGATE_OneParam(FCastleGuideEntryLearned, FName);
DECLARE_MULTICAST_DELEGATE_OneParam(FCastleGuideBookOpenStateChanged, bool);

/** 加载图文百科，管理首次教学弹窗、已收录条目与左下角操作手册面板。 */
UCLASS()
class MOVING_CASTLE_API UCastleGuideSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	bool ShowEntryPopup(FName EntryId, ACastlePlayerController* Controller, FText& OutReason);
	bool ShowGuideBook(ACastlePlayerController* Controller, FText& OutReason);
	/** 预检施工细则要求的词条和两个正式蓝图，成功后重置本次教程的入册进度。 */
	bool BeginTutorial(ACastlePlayerController& Controller, TConstArrayView<FName> RequiredIds, FText& OutReason);
	void CloseCurrentModal();
	bool HasOpenModal() const { return ActivePopup != nullptr || ActiveBook != nullptr; }
	/** 查询左下角操作手册当前是否处于打开状态。 */
	bool IsGuideBookOpen() const { return ActiveBook != nullptr; }
	/** 退出关卡丢弃待确认的弹窗，保留已解锁条目。 */
	void CancelForController(const ACastlePlayerController& Controller);
	bool IsEntryUnlocked(FName EntryId) const { return UnlockedEntryIds.Contains(EntryId); }
	TArray<FName> GetUnlockedEntryIds() const { return UnlockedEntryIds.Array(); }
	FCastleGuideEntryLearned OnGuideEntryLearned;
	/** 操作手册打开或关闭时广播，供左下角问号入口同步激活底板。 */
	FCastleGuideBookOpenStateChanged OnGuideBookOpenStateChanged;

private:
	/** 从当前世界的 GameMode 引用链解析并校验图文百科资产配置。 */
	const UCastleRuntimeAssetsDataAsset* EnsureGuideData(const UWorld* World, FText& OutReason);
	UClass* ValidateRequiredWidgetClass(const UCastleRuntimeAssetsDataAsset& RuntimeAssets, UClass* WidgetClass, const TCHAR* FieldName, FText& OutReason) const;
	void CloseEntryPopup();
	void CloseGuideBook();
	void BindModalController(ACastlePlayerController& Controller);
	void ReleaseModalController();
	void RefreshModalText(ECastleControlMode Mode);

	UPROPERTY(Transient) TObjectPtr<UCastleGuideDataAsset> GuideData;
	UPROPERTY(Transient) TObjectPtr<UCastleGuidePopupWidget> ActivePopup;
	UPROPERTY(Transient) TObjectPtr<UCastleGuideBookWidget> ActiveBook;
	TWeakObjectPtr<ACastlePlayerController> ActiveController;
	TWeakObjectPtr<ACastlePlayerController> TutorialController;
	FDelegateHandle ControlModeChangedHandle;
	TSet<FName> UnlockedEntryIds;
	FName PendingEntryId;
};
