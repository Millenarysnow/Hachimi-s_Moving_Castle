#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "CastlePatrolPathVisualizationSubsystem.generated.h"

class AActor;
class UCastleNavigationSubsystem;
struct FCastleSharedNavigationPath;
class UMaterialInterface;
class UStaticMesh;

/** 当前游戏世界的一条巡逻线。只消费已发布的 Mass 共享路线，不参与寻路、路点编辑或单位移动。 */
UCLASS()
class MOVING_CASTLE_API UCastlePatrolPathVisualizationSubsystem final : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/** 以后由游戏流程调用同一入口；开启后有可走路段才画线，关闭当场移除线条但不清路线。 */
	UFUNCTION(BlueprintCallable, Category="移动城堡|NPC导航")
	bool SetPathDrawingEnabled(bool bEnabled);

	/** 表示开关状态，不代表当前一定已有包含路段的有效闭环。 */
	UFUNCTION(BlueprintPure, Category="移动城堡|NPC导航")
	bool IsPathDrawingEnabled() const { return bDrawingEnabled; }

protected:
	virtual bool DoesSupportWorldType(EWorldType::Type WorldType) const override;
	/** StartMenu 等非玩法 GameMode 地图不创建巡逻线子系统。 */
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	/** 世界开始播放时自动开启巡逻线；专用服务器不启用渲染。 */
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void OnWorldEndPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

private:
	/** 路线版本变化才重建线段；失效发布也立即清除旧线，不在 Tick 中轮询。 */
	UFUNCTION()
	void HandleSharedPathChanged();

	bool RefreshDrawing();
	bool BuildPathSegments(const FCastleSharedNavigationPath& Path);
	bool RejectDrawing(const FString& Reason) const;
	void DestroyPathSegments();
	void StopDrawing();

	UPROPERTY(Transient)
	TObjectPtr<UCastleNavigationSubsystem> Navigation;

	/** 正式样式通过 GameMode 的 DA_CastleRuntimeAssets 强引用链提供，在开关开启时校验并持有。 */
	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> LineMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> LineMaterial;

	/** 一个临时 Actor 持有整条线段；不为每个 NPC 单独构建路径。 */
	UPROPERTY(Transient)
	TObjectPtr<AActor> PathVisualActor;

	bool bDrawingEnabled = false;
};
