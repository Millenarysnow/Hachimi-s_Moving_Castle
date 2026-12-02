#if WITH_DEV_AUTOMATION_TESTS

#include "CastleAffixTypes.h"
#include "Misc/AutomationTest.h"

/** 用独立期望表核对每级上限、每档权重和随机流消费。 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleAffixWeightsTest, "MovingCastle.Logic.Affix.RarityWeights",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleAffixWeightsTest::RunTest(const FString&)
{
	using R = ECastleItemRarity;
	const int32 Expected[4][5] = {{80, 20, 0, 0, 0}, {60, 25, 15, 0, 0}, {45, 25, 20, 10, 0}, {35, 23, 20, 15, 7}};
	FText Reason;
	for (int32 Level = 1; Level <= 4; ++Level)
	{
		const FCastleShopRarityWeights Weights = CastleAffixRules::GetDefaultTowerLevelRarityWeights(Level);
		const R Limit = CastleAffixRules::GetMaxRarityForTowerLevel(Level);
		TestEqual(TEXT("等级每次解锁一档"), static_cast<int32>(Limit), Level + 1);
		TestTrue(TEXT("阶段概率均符合其解锁上限"), CastleAffixRules::ValidateRarityWeights(Weights, Limit, Reason));
		for (int32 Tier = 0; Tier < 5; ++Tier)
		{
			TestEqual(TEXT("权重与策划表一致"), Weights.GetPercentages()[Tier], Expected[Level - 1][Tier]);
		}

		FRandomStream Draw(7987);
		FRandomStream Reference(7987);
		for (int32 Index = 0; Index < 200; ++Index)
		{
			R Actual;
			if (!TestTrue(TEXT("合法权重可抽样"), CastleAffixRules::TrySampleRarityByWeights(Weights, Draw, Actual, Reason))) { return false; }
			const int32 Roll = Reference.RandRange(0, 99);
			int32 End = 0;
			for (int32 Tier = 0; Tier < 5; ++Tier)
			{
				End += Expected[Level - 1][Tier];
				if (Roll < End)
				{
					TestEqual(TEXT("抽样命中精确概率区间"), static_cast<int32>(Actual), Tier + 1);
					break;
				}
			}
		}
	}
	FRandomStream InvalidDraw(7987);
	R InvalidResult = R::Legendary;
	TestFalse(TEXT("空权重拒绝抽样"), CastleAffixRules::TrySampleRarityByWeights({}, InvalidDraw, InvalidResult, Reason));
	TestEqual(TEXT("失败不推进随机流"), InvalidDraw.GetCurrentSeed(), 7987);
	TestEqual(TEXT("失败不返回有效档位"), InvalidResult, R::None);
	TestFalse(TEXT("超出解锁上限的权重被拒绝"), CastleAffixRules::ValidateRarityWeights({0, 0, 100, 0, 0}, R::Uncommon, Reason));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
