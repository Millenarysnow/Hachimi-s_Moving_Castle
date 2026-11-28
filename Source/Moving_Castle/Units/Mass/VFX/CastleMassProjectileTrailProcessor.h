#pragma once

#include "MassEntityQuery.h"
#include "MassObserverProcessor.h"
#include "CastleMassProjectileTrailProcessor.generated.h"

/** 在弹体移动后同步随行组件，渲染层只读实体数据。 */
UCLASS()
class UCastleMassProjectileTrailProcessor : public UMassProcessor
{
	GENERATED_BODY()
public:
	UCastleMassProjectileTrailProcessor();
protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;
private:
	FMassEntityQuery Query;
};

/** 发射时建立组件，任意销毁路径及移除拖尾能力都会开始渐隐。 */
UCLASS()
class UCastleMassProjectileTrailObserver : public UMassObserverProcessor
{
	GENERATED_BODY()
public:
	UCastleMassProjectileTrailObserver();
protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;
private:
	FMassEntityQuery Query;
};
