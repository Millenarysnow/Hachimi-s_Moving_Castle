#pragma once

#include "CoreMinimal.h"
#include "InstanceDataTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "CastleFloatingSwaySubsystem.generated.h"

class ACastleBoard;
class UCastleRoomTraitComponent;
class UInstancedSkinnedMeshComponent;
class USceneComponent;

/** 每个正式对局持有一个摇摆相位，以主塔底中心为枢轴驱动呈现组件。 */
UCLASS()
class MOVING_CASTLE_API UCastleFloatingSwaySubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(EWorldType::Type WorldType) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** 棋盘在主塔及侧格完整初始化后登记，结束时归还所有仍存活的组件。 */
	void RegisterBoard(ACastleBoard& InBoard);
	void UnregisterBoard(const ACastleBoard& InBoard);

	/** 光标可反复改变逻辑目标，传入的是本次刚写入的无偏移姿态。 */
	void UpdateCursor(USceneComponent& Cursor);
	void RemoveCursor(USceneComponent& Cursor);
	/** 门体的 Visibility 命中继续使用功能分支原件，单独登记只渲染的副本。 */
	void RegisterPortal(UCastleRoomTraitComponent& Source);
	void UnregisterPortal(UCastleRoomTraitComponent& Source);
	static bool IsPortalVisual(const USceneComponent& Component);

	/** 计算枢轴局部偏移。测试可读取当前相位和已登记组件的静息变换。 */
	static FTransform ComputeSwayTransform(double TimeSeconds);
	double GetSwayTime() const { return SwayTime; }
	FTransform GetWorldSway() const { return WorldSway; }
	bool TryGetRestTransform(const USceneComponent& Component, FTransform& OutTransform) const;
	/** 返回命中组件当前的视觉偏移，棋盘在静息系中解释占格与法线。 */
	FTransform GetHitSway(const USceneComponent* Component) const;

private:
	friend struct FScopedCastleSwayRest;

	struct FVisual
	{
		FVisual() = default;
		explicit FVisual(const USceneComponent& Component);

		// 原样恢复相对变换，避免在非均匀缩放父级下往返转换静息姿态。
		FTransform Relative = FTransform::Identity;
		FTransform World = FTransform::Identity;
	};

	bool IsActive() const;
	void EnterRest(bool bRefreshVisuals);
	void LeaveRest();
	void RefreshVisuals();
	void CaptureActorVisuals(AActor& Actor);
	void CapturePatrolVisuals();
	void BeforeActorTick(UWorld* World, ELevelTick TickType, float DeltaTime);
	void RestorePatrolVisuals();
	void SyncPortalVisibility();
	void RestoreVisuals();
	void ApplyVisuals();
	bool UpdateWorldSway();

	TWeakObjectPtr<ACastleBoard> Board;
	TMap<TWeakObjectPtr<USceneComponent>, FVisual> Visuals;
	TMap<TWeakObjectPtr<USceneComponent>, FVisual> Cursors;
	TMap<TWeakObjectPtr<UCastleRoomTraitComponent>, TWeakObjectPtr<UCastleRoomTraitComponent>> Portals;
	// 专属批次只写一次组件变换。共享批次保存 NPC 的实例 ID 和原始实例变换。
	TMap<TWeakObjectPtr<USceneComponent>, FVisual> PatrolComponents;
	struct FPatrolInstance
	{
		TWeakObjectPtr<UInstancedSkinnedMeshComponent> Component;
		FPrimitiveInstanceId Id;
		FTransform Local;
		FTransform PreviousLocal;
	};
	TArray<FPatrolInstance> PatrolInstances;
	FDelegateHandle BeforeActorTickHandle;
	FTransform WorldSway = FTransform::Identity;
	FTransform PreviousWorldSway = FTransform::Identity;
	double SwayTime = 0.0;
	int32 RestDepth = 0;
	bool bRefreshAtScopeExit = false;
};

/** 供布局修改或静息采样使用。嵌套作用域在最外层退出时才刷新并恢复当前相位。 */
struct MOVING_CASTLE_API FScopedCastleSwayRest
{
	explicit FScopedCastleSwayRest(UWorld* World, bool bRefreshVisuals = false);
	~FScopedCastleSwayRest();
	FScopedCastleSwayRest(const FScopedCastleSwayRest&) = delete;
	FScopedCastleSwayRest& operator=(const FScopedCastleSwayRest&) = delete;

private:
	TWeakObjectPtr<UCastleFloatingSwaySubsystem> Subsystem;
};
