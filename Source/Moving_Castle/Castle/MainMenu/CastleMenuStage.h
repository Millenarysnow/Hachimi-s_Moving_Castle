#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CastleMenuStage.generated.h"

class UFont;
class UMaterialInterface;
class UTexture2D;
class UCastleMenuModel;
class UCastleLoadingScreenDataAsset;

/** 从发布脚本到关卡引用固定顺序，两种模式共用框架和卡片底图。 */
enum class ECastleControlModeArt : uint8 { Frame, CardNormal, CardSelected, ClassicPreview, DesignPreview, Count };

/** 独立菜单舞台。模型随转轴运动，摄影机、布光和纸面保持在世界或屏幕空间。 */
UCLASS()
class ACastleMenuStage : public AActor
{
	GENERATED_BODY()
public:
	ACastleMenuStage();
	/** 设计坐标表中的 14 个切图按发布脚本的顺序保存，由菜单地图随 Cook 引用。 */
	UPROPERTY(EditAnywhere, Category="开始界面") TArray<TObjectPtr<UTexture2D>> MenuTextures;
	UPROPERTY(EditAnywhere, Category="开始界面") TObjectPtr<UFont> MenuFont;
	UPROPERTY(EditAnywhere, Category="开始界面") TObjectPtr<UMaterialInterface> PaperMaterial;
	/** 已显式进入 Cook 的开始地图保留硬引用，让从任意地图启动的加载配置都包含在包中。 */
	UPROPERTY(EditAnywhere, Category="加载界面") TObjectPtr<UCastleLoadingScreenDataAsset> LoadingScreenConfig;
	/** 单独保存五张模式切图，原菜单的 14 张切图继续使用原来的布局顺序。 */
	UPROPERTY(EditAnywhere, Category="操作模式") TArray<TObjectPtr<UTexture2D>> ControlModeTextures;

	/** 在创建画刷前校验对象路径、源规格和运行纹理属性。 */
	bool ValidateControlModeTextures(FString& OutError) const;

	bool ShowModel(const UCastleMenuModel& Model, FString& Error);
	virtual void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;
	virtual void Tick(float DeltaSeconds) override;
private:
	UPROPERTY() TObjectPtr<USceneComponent> Pivot;
	/** 已提交模型的全周回转圆柱，尺寸变化只重算相机、不重新采样存档。 */
	double SweepRadius = 0.0;
	double HalfHeight = 0.0;
	double SpinAngle = 0.0;
};
