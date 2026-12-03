#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Castle/Automation/CastlePIEAutomation.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "CastleBackpackComponent.h"
#include "CastleBackpackTestObserver.h"
#include "CastleBuildingTestUtilities.h"
#include "CastleBuildingDefinition.h"
#include "Components/Button.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Image.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/PanelWidget.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Items/CastleBadgeSubsystem.h"
#include "Items/CastleItemGrantLibrary.h"
#include "Items/CastlePendingRoomReward.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Tests/AutomationCommon.h"
#include "UI/Items/CastleBadgeBarWidget.h"
#include "UI/Items/CastleBadgeReplaceModalWidget.h"
#include "Items/Tests/CastleInventoryTestAccess.h"
#include "Items/CastleInventorySession.h"
#include "UI/Items/CastleWildcardRoomPickerWidget.h"
#include "UI/Cards/CastleShopCardWidget.h"

namespace CastleItemTests
{
	UCastleBuildingDefinition* LoadDefinition(const TCHAR* Name)
	{
		return LoadObject<UCastleBuildingDefinition>(nullptr, *FString::Printf(
			TEXT("/Game/MovingCastle/Data/Buildings/DA_%s.DA_%s"), Name, Name));
	}

}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleInfiniteBackpackTest, "MovingCastle.Items.Backpack.InfiniteStacks",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleInfiniteBackpackTest::RunTest(const FString& Parameters)
{
	auto* Definition = CastleItemTests::LoadDefinition(TEXT("ArcherTower"));
	auto* Backpack = NewObject<UCastleBackpackComponent>();
	FText Reason;
	if (!TestNotNull(TEXT("正式箭塔定义"), Definition)) { return false; }

	// 使用二十个合法身份和三个不同定义填充存储区，验证跨越最小行数后的扩行。
	TArray<FCastleBuildingDescriptor> Cards;
	for (const TCHAR* Name : {TEXT("ArcherTower"), TEXT("CannonTower"), TEXT("Farm")})
	{
		auto* Building = CastleItemTests::LoadDefinition(Name);
		if (!TestNotNull(TEXT("有效发牌定义"), Building)) { return false; }
		for (const ECastleTileColor Color : CastleTileColors::GetPlayable())
		{
			for (int32 Rarity = 1; Rarity <= 5; ++Rarity)
			{
				if (!Building->CreateDescriptor(1, Color, static_cast<ECastleItemRarity>(Rarity),
					Cards.AddDefaulted_GetRef(), Reason)) { AddError(Reason.ToString()); return false; }
			}
		}
	}
	if (!TestTrue(TEXT("不同身份填入两区"), Backpack->TryAddCards(Cards, Reason))) { return false; }
	TestEqual(TEXT("十栏加五个存储实占行与一个尾空行"), Backpack->GetStorageRowCount(), 6);

	FCastleBuildingDescriptor Removed;
	TestTrue(TEXT("消费快捷栏第一格"), Backpack->TryConsumeOneFromHotbar(0, Removed, Reason));
	TestTrue(TEXT("后续槽位不会前移"), Backpack->GetInventory().Hotbar[0].IsEmpty()
		&& CastleRoomCards::HaveSameIdentity(Backpack->GetInventory().Hotbar[1].Descriptor, Cards[1]));
	int32 Slot = INDEX_NONE;
	TestTrue(TEXT("同款存储栈优先于快捷栏空槽"), Backpack->TryAddItem(Cards[10], Slot, Reason));
	TestEqual(TEXT("同身份进入存储区原栈"), Backpack->GetInventory().Storage[0].Count, 2);
	TestTrue(TEXT("单格能容纳二十亿叠牌"), Backpack->TryAddCard(Cards[10], 1999999998, Reason));
	TestEqual(TEXT("同格恰有二十亿张且不拆栈"), Backpack->GetStorageSlots()[0].Count, 2000000000);
	TestTrue(TEXT("支持从二十亿继续增长到整数上限"), Backpack->TryAddCard(Cards[10], MAX_int32 - 2000000000, Reason));
	const int64 Before = Backpack->GetItemCount();
	const FCastleBuildingDescriptor Overflow[] = {Cards[0], Cards[10]};
	AddExpectedError(TEXT("堆叠张数无效或超过整数上限"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("第二项溢出使第一项一起回滚"), Backpack->TryAddCards(Overflow, Reason));
	TestEqual(TEXT("失败不增加任何牌"), Backpack->GetItemCount(), Before);
	TestTrue(TEXT("第一项候选槽仍为空"), Backpack->GetInventory().Hotbar[0].IsEmpty());
	TestTrue(TEXT("移走末两行实际占用后收缩至四行"),
		Backpack->TrySetSlot({true, 49}, {}, Reason));
	TArray<TPair<FCastleInventorySlotRef, FCastleInventorySlot>> TailEdits;
	for (int32 Index = 30; Index < 49; ++Index) { TailEdits.Emplace(FCastleInventorySlotRef{true, Index}, FCastleInventorySlot{}); }
	TestTrue(TEXT("整批移除尾端占用"), Backpack->TryApplySlotEdits(TailEdits, Reason));
	TestEqual(TEXT("尾空行规范化到四行"), Backpack->GetStorageRowCount(), 4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleInventoryInteractionsTest, "MovingCastle.Inventory.MCInteractions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleInventoryInteractionsTest::RunTest(const FString& Parameters)
{
	auto* Definition = CastleItemTests::LoadDefinition(TEXT("ArcherTower"));
	auto* Backpack = NewObject<UCastleBackpackComponent>();
	auto* Session = NewObject<UCastleInventorySession>();
	FCastleBuildingDescriptor Card;
	FText Reason;
	int32 Index = INDEX_NONE;
	if (!TestNotNull(TEXT("正式箭塔定义"), Definition)
		|| !Definition->CreateDescriptor(1, ECastleTileColor::Blue, ECastleItemRarity::Rare, Card, Reason)
		|| !Backpack->TryAddItem(Card, Index, Reason) || !Session->Open(Backpack, Reason))
	{
		AddError(Reason.ToString());
		return false;
	}
	FCastleInventoryTestAccess::SetCount(*Backpack, {false, 0}, 13);
	TestTrue(TEXT("右击拿起向上取整一半"), Session->HandleRightClick({false, 0}, Reason));
	TestEqual(TEXT("光标七张"), Session->GetCursorStack().Count, 7);
	TestTrue(TEXT("开始左键分摊"), Session->BeginDragDistribute(false, {true, 0}, Reason));
	Session->AddDragDistributeSlot({true, 1});
	Session->AddDragDistributeSlot({true, 2});
	FCastleInventoryState Preview;
	FCastleInventorySlot PreviewCursor;
	TestTrue(TEXT("预览候选库存"), Session->PreviewDrag(Preview, PreviewCursor, Reason));
	TestEqual(TEXT("左键均分后光标剩一张"), PreviewCursor.Count, 1);
	TestEqual(TEXT("预览时未修改真实库存"), Backpack->GetStorageItemCount(), int64{0});
	TestTrue(TEXT("原子提交分摊"), Session->CommitDragDistribute(Reason));
	TestEqual(TEXT("存储区三格各获得两张"), Backpack->GetStorageItemCount(), int64{6});
	TestTrue(TEXT("双击从两区聚合同款"), Session->Collect({true, 1}, Reason));
	TestEqual(TEXT("重新收集全部十三张"), Session->GetCursorStack().Count, 13);
	TestTrue(TEXT("开始右键分摊"), Session->BeginDragDistribute(true, {true, 0}, Reason));
	Session->AddDragDistributeSlot({true, 1});
	Session->AddDragDistributeSlot({true, 2});
	TestTrue(TEXT("右拖每个划过槽只放一张"), Session->CommitDragDistribute(Reason));
	TestEqual(TEXT("右拖总计放三张"), Backpack->GetStorageItemCount(), int64{3});
	TestTrue(TEXT("关闭后归还光标牌"), Session->CloseAndReturnCursor(Reason));
	TestEqual(TEXT("关闭后数量守恒"), Backpack->GetItemCount(), int64{13});
	TestTrue(TEXT("重新打开继续调整"), Session->Open(Backpack, Reason));
	TestTrue(TEXT("Shift 双击同款全部跨区"), Session->QuickMove({true, 0}, true, Reason));
	TestEqual(TEXT("全部进入快捷栏原栈"), Backpack->GetInventory().Hotbar[0].Count, 13);
	TestTrue(TEXT("Shift 点击转回存储区"), Session->QuickMove({false, 0}, false, Reason));
	TestTrue(TEXT("悬停数字键允许换至空快捷栏槽"), Session->HandleHotbarSwapKey({true, 0}, 9, Reason));
	TestEqual(TEXT("数字键 0 对应第十槽"), Backpack->GetInventory().Hotbar[9].Count, 13);
	const FCastleInventorySlotRef Ninth{false, 9};
	TestTrue(TEXT("左键从第十槽拿整组"), Session->HandleLeftClick(Ninth, Reason));
	TestTrue(TEXT("右键向空槽只放一张"), Session->HandleRightClick({true, 4}, Reason));
	TestEqual(TEXT("留在光标上的十二张"), Session->GetCursorStack().Count, 12);
	FCastleBuildingDescriptor Other = Card;
	Other.Color = ECastleTileColor::Green;
	TestTrue(TEXT("准备异款槽位"), Backpack->TrySetSlot({true, 5}, {Other, 2}, Reason));
	TestTrue(TEXT("右键点异款时整组交换"), Session->HandleRightClick({true, 5}, Reason));
	TestTrue(TEXT("光标拿到两张异款"), Session->GetCursorStack().Count == 2
		&& CastleRoomCards::HaveSameIdentity(Session->GetCursorStack().Descriptor, Other));
	TestTrue(TEXT("关闭会话"), Session->CloseAndReturnCursor(Reason));
	TestEqual(TEXT("新增两张样本，关闭后同款总数守恒"), Backpack->GetItemCount(), int64{15});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleWildcardItemTest, "MovingCastle.Items.Wildcard.SelectionAndCommit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleWildcardItemTest::RunTest(const FString& Parameters)
{
	auto* Definition = CastleItemTests::LoadDefinition(TEXT("ArcherTower"));
	if (!TestNotNull(TEXT("功能房已配置"), Definition))
	{
		return false;
	}
	const TArray<TObjectPtr<UCastleBuildingDefinition>> Pool{Definition};
	auto* Backpack = NewObject<UCastleBackpackComponent>();
	FText Reason;
	FCastleWildcardRoomOptions Options;
	FCastleWildcardRoomSpec Spec;
	Spec.MaxRarity = ECastleItemRarity::Legendary;
	if (!TestTrue(TEXT("空集展开全部合法选项"), Spec.TryResolveOptions(Pool, Options, Reason)))
	{
		return false;
	}
	const TArray<ECastleTileColor> ExpectedColors = {
		ECastleTileColor::Red, ECastleTileColor::Yellow, ECastleTileColor::Blue, ECastleTileColor::Green
	};
	TestTrue(TEXT("工坊按红黄蓝绿提供四个默认选项"), Options.Colors == ExpectedColors);
	TestEqual(TEXT("五档稀有度"), Options.Rarities.Num(), 5);

	// 旧色值留在资产的显式选项时应拒绝整组配置，防止颜色被静默忽略。
	Spec.AllowedColors = {ECastleTileColor::Red, static_cast<ECastleTileColor>(5)};
	AddExpectedError(TEXT("色值 5 非正式颜色"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("工坊拒绝显式配置旧紫色序号"), Spec.TryResolveOptions(Pool, Options, Reason));

	Spec.AllowedColors = {ECastleTileColor::Red, ECastleTileColor::Blue};
	Spec.AllowedRarities = {ECastleItemRarity::Rare, ECastleItemRarity::Epic, ECastleItemRarity::Legendary};
	UCastlePendingRoomReward* Reward;
	if (!TestTrue(TEXT("准备红蓝色与大数字待领卡"), UCastleItemGrantLibrary::TryCreateWildcardReward(
		INVTEXT("红蓝测试卡"), Spec, Backpack, Pool, Reward, Reason))
		|| !TestNotNull(TEXT("奖励句柄"), Reward))
	{
		return false;
	}
	TestEqual(TEXT("点击前不改变库存"), Backpack->GetItemCount(), int64{0});
	AddExpectedError(TEXT("当前奖励没有打开的属性选择"), EAutomationExpectedErrorFlags::Contains, 1);
	bool bTemp;
	int32 Index;
	TestFalse(TEXT("不能绕过获取直接确认"), Reward->TryConfirmClaim(Definition, ECastleTileColor::Red, ECastleItemRarity::Legendary, bTemp, Index, Reason));
	TestTrue(TEXT("点击获取后列出选项"), Reward->TryBeginClaim(Options, Reason));
	TestEqual(TEXT("只有两种颜色"), Options.Colors.Num(), 2);
	TestEqual(TEXT("只有三种数字"), Options.Rarities.Num(), 3);
	AddExpectedError(TEXT("万能卡确认失败"), EAutomationExpectedErrorFlags::Contains, 2);
	TestFalse(TEXT("未选颜色不能入库"), Reward->TryConfirmClaim(Definition, ECastleTileColor::Gray, ECastleItemRarity::Legendary, bTemp, Index, Reason));
	TestFalse(TEXT("配置以外的稀有度不能入库"), Reward->TryConfirmClaim(Definition, ECastleTileColor::Red, ECastleItemRarity::Common, bTemp, Index, Reason));
	TestTrue(TEXT("取消使奖励回到待领取"), Reward->TryCancelClaim(Reason));
	TestEqual(TEXT("取消时库存仍为空"), Backpack->GetItemCount(), int64{0});
	TestTrue(TEXT("取消后可以再次打开"), Reward->TryBeginClaim(Options, Reason));
	TestTrue(TEXT("以合法组合确认领取"), Reward->TryConfirmClaim(Definition, ECastleTileColor::Blue, ECastleItemRarity::Legendary, bTemp, Index, Reason));
	TestTrue(TEXT("奖励句柄全局标记为已领取"), Reward->IsClaimed());
	TestEqual(TEXT("库存只获得一张确定牌"), Backpack->GetItemCount(), int64{1});

	FCastleBuildingDescriptor Card;
	if (TestTrue(TEXT("读取具体卡牌"), Backpack->TryGetItemAt(0, Card)))
	{
		TestEqual(TEXT("具体建筑定义"), Card.Definition.Get(), Definition);
		TestEqual(TEXT("具体颜色"), Card.Color, ECastleTileColor::Blue);
		TestEqual(TEXT("具体数字"), Card.Rarity, ECastleItemRarity::Legendary);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleBadgeItemTest, "MovingCastle.Items.Badges.CapacityEffectsAndWorldLifetime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleBadgeItemTest::RunTest(const FString& Parameters)
{
	UGameInstance* Instance = NewObject<UGameInstance>(GEngine);
	Instance->InitializeStandalone();
	FWorldContext* Context = Instance->GetWorldContext();
	UWorld* FirstWorld = Instance->GetWorld();
	UWorld* SecondWorld = nullptr;
	ON_SCOPE_EXIT
	{
		Instance->Shutdown();
		GEngine->DestroyWorldContext(Instance->GetWorld());
		if (SecondWorld) { SecondWorld->DestroyWorld(false); }
		if (FirstWorld) { FirstWorld->DestroyWorld(false); }
	};
	UCastleBadgeSubsystem* Badges = Instance->GetSubsystem<UCastleBadgeSubsystem>();
	if (!TestNotNull(TEXT("真实 GameInstance 创建徽章子系统"), Badges))
	{
		return false;
	}
	TestEqual(TEXT("默认蓝房数字"), Badges->GetBlueRoomAffixBonus(), int64{0});
	TestEqual(TEXT("默认升级赠牌"), Badges->GetUpgradeBonusRoomCards(), int64{0});
	TestEqual(TEXT("默认主塔血量"), Badges->GetMainTowerHealthMultiplier(), 1.0);
	TestEqual(TEXT("默认箭塔射速"), Badges->GetArcherFireRateMultiplier(), 1.0);
	TestEqual(TEXT("无徽章时常规房间射速"), Badges->GetGlobalTowerFireRateMultiplier(true), 1.0f);
	TestEqual(TEXT("无徽章时常规召唤物速度"), Badges->GetSummonSpeedMultiplier(true), 1.0f);
	TestEqual(TEXT("无徽章时敌人正常攻速"), Badges->GetEnemyAttackSpeedMultiplier(0.2f), 1.0f);

	FText Reason;
	bool bReplace;
	FCastleBadgeDefinition Badge;
	// 五种已接线徽章占前五槽，第六枚也选择非低血量类型。
	const ECastleBadgeType InitialTypes[] = {ECastleBadgeType::BlueAbacus, ECastleBadgeType::WorkshopRefund,
		ECastleBadgeType::BalloonRack, ECastleBadgeType::QuickstringPass, ECastleBadgeType::BurstAlarm,
		ECastleBadgeType::FirepowerCard};
	for (const ECastleBadgeType Type : InitialTypes)
	{
		FCastleBadgeDefinition::TryMakeStandard(Type, Badge);
		TestTrue(TEXT("前六枚直接加入"), Badges->TryAcquireBadge(Badge, bReplace, Reason));
		TestFalse(TEXT("前六枚无需选择"), bReplace);
	}
	TestEqual(TEXT("蓝房数字加一"), Badges->GetBlueRoomAffixBonus(), int64{1});
	TestEqual(TEXT("升级赠两张卡"), Badges->GetUpgradeBonusRoomCards(), int64{2});
	TestTrue(TEXT("主塔生命为 1.2 倍"), FMath::IsNearlyEqual(Badges->GetMainTowerHealthMultiplier(), 1.2, 1e-6));
	TestTrue(TEXT("箭塔射速为 1.2 倍"), FMath::IsNearlyEqual(Badges->GetArcherFireRateMultiplier(), 1.2, 1e-6));
	TestEqual(TEXT("未触发时为 1 倍"), Badges->GetGlobalTowerFireRateMultiplier(false), 1.0f);
	TestEqual(TEXT("首次掉血后全房间射速翻倍"), Badges->GetGlobalTowerFireRateMultiplier(true), 2.0f);
	TestEqual(TEXT("首次掉血后召唤物移动翻倍"), Badges->GetSummonSpeedMultiplier(true), 2.0f);

	FCastleBadgeDefinition::TryMakeStandard(ECastleBadgeType::EmergencyBallast, Badge);
	// 清场徽章放在首批之外，验证待替换状态不会提前影响敌人攻速。
	TestTrue(TEXT("第七枚成为候选"), Badges->TryAcquireBadge(Badge, bReplace, Reason));
	TestTrue(TEXT("第七枚需要替换选择"), bReplace);
	TestEqual(TEXT("候选徽章仍无效果"), Badges->GetEnemyAttackSpeedMultiplier(0.2f), 1.0f);
	Badges->DiscardPendingBadge();
	TestEqual(TEXT("舍弃后持有仍是六枚"), Badges->GetBadges().Num(), 6);
	TestTrue(TEXT("再次获取第七种徽章"), Badges->TryAcquireBadge(Badge, bReplace, Reason));
	TestTrue(TEXT("替换首槽"), Badges->TryReplaceBadgeAt(0, Badge, Reason));
	TestEqual(TEXT("替换后仍是六枚"), Badges->GetBadges().Num(), 6);
	TestEqual(TEXT("主塔 20% 生命时敌人攻速减半"), Badges->GetEnemyAttackSpeedMultiplier(0.20f), 0.5f);
	TestEqual(TEXT("主塔 21% 生命时攻速正常"), Badges->GetEnemyAttackSpeedMultiplier(0.21f), 1.0f);

	// 将同一 GameInstance 绑定到第二个游戏世界，再读取同一组槽位。
	SecondWorld = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("第二个游戏世界"), SecondWorld))
	{
		return false;
	}
	SecondWorld->SetGameInstance(Instance);
	Context->SetCurrentWorld(SecondWorld);
	auto* AfterTravel = SecondWorld->GetGameInstance()->GetSubsystem<UCastleBadgeSubsystem>();
	TestEqual(TEXT("新世界继续使用原子系统"), AfterTravel, Badges);
	TestEqual(TEXT("六枚徽章完整保留"), AfterTravel->GetBadges().Num(), 6);
	TestEqual(TEXT("保留替换后的第一槽"), AfterTravel->GetBadges()[0].Type, ECastleBadgeType::EmergencyBallast);
	TestEqual(TEXT("新一场战斗没有保留触发标志"), AfterTravel->GetGlobalTowerFireRateMultiplier(false), 1.0f);

	for (int32 Index = 1; Index <= static_cast<int32>(ECastleBadgeType::EmergencyBallast); ++Index)
	{
		Badges->ClearAllBadgesForTesting();
		const auto Type = static_cast<ECastleBadgeType>(Index);
		FCastleBadgeDefinition::TryMakeStandard(Type, Badge);
		TestTrue(TEXT("第一枚进入空槽"), Badges->TryAcquireBadge(Badge, bReplace, Reason));
		TestTrue(TEXT("第二枚同名徽章进入另一槽"), Badges->TryAcquireBadge(Badge, bReplace, Reason));
		switch (Type)
		{
		case ECastleBadgeType::BlueAbacus:
			TestEqual(TEXT("两枚蓝房数字加二"), Badges->GetBlueRoomAffixBonus(), int64{2});
			break;
		case ECastleBadgeType::WorkshopRefund:
			TestEqual(TEXT("两枚合计赠四张"), Badges->GetUpgradeBonusRoomCards(), int64{4});
			break;
		case ECastleBadgeType::BalloonRack:
			TestTrue(TEXT("两枚主塔生命徽章加算至 1.4 倍"),
				FMath::IsNearlyEqual(Badges->GetMainTowerHealthMultiplier(), 1.4, 1e-6));
			break;
		case ECastleBadgeType::QuickstringPass:
			TestTrue(TEXT("两枚箭塔射速徽章加算至 1.4 倍"),
				FMath::IsNearlyEqual(Badges->GetArcherFireRateMultiplier(), 1.4, 1e-6));
			break;
		case ECastleBadgeType::BurstAlarm:
			TestEqual(TEXT("两枚首次掉血徽章仍固定两倍"), Badges->GetGlobalTowerFireRateMultiplier(true), 2.0f);
			TestEqual(TEXT("两枚首次掉血徽章仍固定两倍移速"), Badges->GetSummonSpeedMultiplier(true), 2.0f);
			break;
		case ECastleBadgeType::EmergencyBallast:
			TestEqual(TEXT("两枚低血量压制仍固定减半"), Badges->GetEnemyAttackSpeedMultiplier(0.20f), 0.5f);
			break;
		default:
			AddError(TEXT("六种已有徽章的效果测试缺少断言。"));
			return false;
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCastleItemWidgetAssetTest, "MovingCastle.Items.UI.WBPBindings",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCastleItemWidgetAssetTest::RunTest(const FString& Parameters)
{
	// 生成类仍须继承原生基类，设计器中的必需子控件由正式资产提供。
	auto Verify = [this](const TCHAR* Name, UClass* Parent, const std::initializer_list<const TCHAR*> Bindings)
	{
		const FString Path = FString::Printf(TEXT("/Game/MovingCastle/UI/Items/%s.%s_C"), Name, Name);
		UClass* Class = LoadClass<UUserWidget>(nullptr, *Path);
		auto* Generated = Cast<UWidgetBlueprintGeneratedClass>(Class);
		if (!TestNotNull(Name, Generated) || !TestEqual(TEXT("占位 WBP 使用预期 C++ 父类"), Generated->GetSuperClass(), Parent))
		{
			return;
		}
		const UWidgetTree* Tree = Generated->GetWidgetTreeArchetype();
		if (TestNotNull(TEXT("WBP 已生成 WidgetTree"), Tree))
		{
			for (const TCHAR* Binding : Bindings)
			{
				TestNotNull(Binding, Tree->FindWidget(FName(Binding)));
			}
		}
	};
	Verify(TEXT("WBP_BadgeBar"), UCastleBadgeBarWidget::StaticClass(),
		{TEXT("BadgeSlots")});
	// 直接核对正式 WBP 的布局，确保可命中的子槽不会被根容器屏蔽。
	const auto* BadgeBarClass = Cast<UWidgetBlueprintGeneratedClass>(LoadClass<UCastleBadgeBarWidget>(nullptr,
		TEXT("/Game/MovingCastle/UI/Items/WBP_BadgeBar.WBP_BadgeBar_C")));
	const UWidgetTree* BadgeBarTree = BadgeBarClass ? BadgeBarClass->GetWidgetTreeArchetype() : nullptr;
	const auto* BadgeSlots = BadgeBarTree ? Cast<UHorizontalBox>(BadgeBarTree->RootWidget) : nullptr;
	if (TestNotNull(TEXT("徽章栏根控件为单排横向容器"), BadgeSlots))
	{
		TestEqual(TEXT("横向容器是正式绑定 BadgeSlots"), BadgeSlots->GetFName(), FName(TEXT("BadgeSlots")));
		TestEqual(TEXT("根容器保留子槽命中"), BadgeSlots->GetVisibility(), ESlateVisibility::SelfHitTestInvisible);
		TestEqual(TEXT("一行恰有六个正式徽章槽"), BadgeSlots->GetChildrenCount(), 6);
		const FSoftObjectPath RequiredFrame(TEXT("/Game/MovingCastle/UI/Textures/T_UI_BadgeSlot.T_UI_BadgeSlot"));
		// 自动宽度由各槽的 47×47 底框与 2 像素间距组成，核对美术交付的整条尺寸。
		FVector2D RowSize = FVector2D::ZeroVector;
		for (int32 Index = 0; Index < BadgeSlots->GetChildrenCount(); ++Index)
		{
			const auto* BadgeSlot = Cast<UOverlay>(BadgeSlots->GetChildAt(Index));
			const auto* RowSlot = BadgeSlot ? Cast<UHorizontalBoxSlot>(BadgeSlot->Slot) : nullptr;
			const auto* Frame = BadgeSlot ? Cast<UImage>(BadgeSlot->GetChildAt(0)) : nullptr;
			if (TestNotNull(TEXT("徽章在横向槽内使用叠层底框"), RowSlot)
				&& TestNotNull(TEXT("徽章槽的第一层为正式底框"), Frame))
			{
				const FMargin Padding = RowSlot->GetPadding();
				const FVector2D FrameSize = Frame->GetBrush().GetImageSize();
				TestTrue(TEXT("每槽保留固定宽度及相邻 2 像素间距"), RowSlot->GetSize().SizeRule == ESlateSizeRule::Automatic
					&& Padding == FMargin(Index == 0 ? 0.f : 2.f, 0.f, 0.f, 0.f));
				TestEqual(TEXT("每槽使用原六边形底框 T_UI_BadgeSlot"),
					FSoftObjectPath(Frame->GetBrush().GetResourceObject()), RequiredFrame);
				TestEqual(TEXT("六边形底框保持 47×47"), FrameSize, FVector2D(47, 47));
				RowSize.X += FrameSize.X + Padding.Left + Padding.Right;
				RowSize.Y = FMath::Max(RowSize.Y, FrameSize.Y + Padding.Top + Padding.Bottom);
			}
			const auto* Icon = BadgeSlot ? Cast<UImage>(BadgeSlot->GetChildAt(1)) : nullptr;
			const auto* IconLayout = Icon ? Cast<UOverlaySlot>(Icon->Slot) : nullptr;
			if (TestNotNull(TEXT("图标位于叠层布局中"), IconLayout))
			{
				TestTrue(TEXT("30 像素图标水平垂直居中"), Icon->GetBrush().GetImageSize() == FVector2D(30, 30)
					&& IconLayout->GetHorizontalAlignment() == HAlign_Center && IconLayout->GetVerticalAlignment() == VAlign_Center);
			}
		}
		TestEqual(TEXT("单排徽章总尺寸为 292×47"), RowSize, FVector2D(292, 47));
	}
	Verify(TEXT("WBP_BadgeReplaceModal"), UCastleBadgeReplaceModalWidget::StaticClass(),
		{TEXT("PendingBadgeLabel"), TEXT("ReplaceSlots"), TEXT("DiscardButton")});
	Verify(TEXT("WBP_WildcardRoomPicker"), UCastleWildcardRoomPickerWidget::StaticClass(),
		{TEXT("ClaimButton"), TEXT("ClaimLabel"), TEXT("PickerPanel"), TEXT("RewardTitle"), TEXT("StatusText"),
		TEXT("DefinitionChoices"), TEXT("ColorChoices"), TEXT("RarityChoices"), TEXT("ConfirmButton"), TEXT("CancelButton"),
		TEXT("CloseButton"), TEXT("OptionStyleTemplate"), TEXT("OptionTextTemplate"), TEXT("ColorStyleTemplate"),
		TEXT("PreviewCardSlot"), TEXT("PreviewPlaceholder")});

	// 卡牌初始化依赖本地玩家视口，采用主地图真实棋盘与玩家上下文。
	if (!CastlePIEAutomation::StartPIE(*this, TEXT("/Game/MovingCastle/Maps/MainMap"))) { return false; }
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Deadline = FPlatformTime::Seconds() + 45.0]()
	{
		UWorld* World = GEditor->PlayWorld;
		auto* Player = World ? World->GetFirstPlayerController() : nullptr;
		if (!Player && FPlatformTime::Seconds() < Deadline) { return false; }
		const auto* Board = World ? Cast<ACastleBoard>(UGameplayStatics::GetActorOfClass(World, ACastleBoard::StaticClass())) : nullptr;
		if (!TestNotNull(TEXT("万能卡摄影棋盘"), Board) || !TestNotNull(TEXT("万能卡本地玩家"), Player)) { return true; }
		auto* Definition = CastleItemTests::LoadDefinition(TEXT("ArcherTower"));
		auto* Backpack = NewObject<UCastleBackpackComponent>(World->GetGameInstance());
		const auto PickerClass = LoadClass<UCastleWildcardRoomPickerWidget>(nullptr,
			TEXT("/Game/MovingCastle/UI/Items/WBP_WildcardRoomPicker.WBP_WildcardRoomPicker_C"));
		if (!Definition || !PickerClass)
		{
			AddError(TEXT("缺少验收使用的箭塔或已保存的 WBP 类。"));
			return true;
		}
		auto* Picker = CreateWidget<UCastleWildcardRoomPickerWidget>(Player, PickerClass);
		FText Reason;
		if (!TestNotNull(TEXT("实例化 WBP 万能卡"), Picker)) { return true; }

		FCastleWildcardRoomSpec Spec;
		Spec.AllowedRarities = {ECastleItemRarity::Rare};
		const TArray<TObjectPtr<UCastleBuildingDefinition>> Pool{Definition};
		UCastlePendingRoomReward* Reward = nullptr;
		if (!TestTrue(TEXT("准备颜色待选，建筑与数字固定的万能卡"),
			UCastleItemGrantLibrary::TryCreateWildcardReward(INVTEXT("颜色房间"), Spec, Backpack, Pool, Reward, Reason))
			|| !TestTrue(TEXT("WBP 万能卡的完整绑定"), Picker->BindReward(Reward, Reason)))
		{
			return true;
		}
		auto* Claim = Cast<UButton>(Picker->GetWidgetFromName(TEXT("ClaimButton")));
		auto* Confirm = Cast<UButton>(Picker->GetWidgetFromName(TEXT("ConfirmButton")));
		auto* Close = Cast<UButton>(Picker->GetWidgetFromName(TEXT("CloseButton")));
		auto* Panel = Picker->GetWidgetFromName(TEXT("PickerPanel"));
		auto* PreviewSlot = Cast<USizeBox>(Picker->GetWidgetFromName(TEXT("PreviewCardSlot")));
		auto* Placeholder = Picker->GetWidgetFromName(TEXT("PreviewPlaceholder"));
		auto* Definitions = Cast<UPanelWidget>(Picker->GetWidgetFromName(TEXT("DefinitionChoices")));
		auto* Colors = Cast<UPanelWidget>(Picker->GetWidgetFromName(TEXT("ColorChoices")));
		auto* Numbers = Cast<UPanelWidget>(Picker->GetWidgetFromName(TEXT("RarityChoices")));
		if (!Claim || !Confirm || !Close || !Panel || !PreviewSlot || !Placeholder || !Definitions || !Colors || !Numbers)
		{
			AddError(TEXT("实例化的万能卡 WBP 缺少必需的布局或按钮。"));
			return true;
		}
		TestEqual(TEXT("点击获取前 WBP 属性面板折叠"), Panel->GetVisibility(), ESlateVisibility::Collapsed);
		Claim->OnClicked.Broadcast();
		TestEqual(TEXT("点击获取后显示 WBP 属性面板"), Panel->GetVisibility(), ESlateVisibility::Visible);
		TestFalse(TEXT("未选颜色时禁用确认"), Confirm->GetIsEnabled());
		TestNull(TEXT("未选齐时没有实例化预览卡"), PreviewSlot->GetContent());
		TestEqual(TEXT("未选齐时显示线稿"), Placeholder->GetVisibility(), ESlateVisibility::HitTestInvisible);
		if (!TestEqual(TEXT("固定定义只生成一个按钮"), Definitions->GetChildrenCount(), 1)
			|| !TestEqual(TEXT("固定数字只生成一个按钮"), Numbers->GetChildrenCount(), 1)
			|| !TestEqual(TEXT("只开放四种玩法色"), Colors->GetChildrenCount(), 4))
		{
			return true;
		}
		TestFalse(TEXT("唯一建筑按钮自动锁定"), Definitions->GetChildAt(0)->GetIsEnabled());
		TestFalse(TEXT("唯一数字按钮自动锁定"), Numbers->GetChildAt(0)->GetIsEnabled());
		Close->OnClicked.Broadcast();
		TestEqual(TEXT("右上关闭取消本次选择"), Claim->GetVisibility(), ESlateVisibility::Visible);
		TestEqual(TEXT("取消后无卡进入临时栏"), Backpack->GetStorageItemCount(), int64{0});
		Claim->OnClicked.Broadcast();
		UButton* Yellow = Cast<UButton>(Colors->GetChildAt(1));
		if (!TestNotNull(TEXT("第二个选项是可点击颜色按钮"), Yellow))
		{
			return true;
		}
		Yellow->OnClicked.Broadcast();
		TestTrue(TEXT("选完颜色后允许确认"), Confirm->GetIsEnabled());
		auto* CardPreview = Cast<UCastleShopCardWidget>(PreviewSlot->GetContent());
		if (!TestNotNull(TEXT("选择黄色后已挂载正式 3D 卡牌"), CardPreview)) { return true; }
		TestEqual(TEXT("预览建筑与唯一候选一致"), CardPreview->GetDescriptor().Definition.Get(), Definition);
		TestEqual(TEXT("预览卡应用黄色"), CardPreview->GetDescriptor().Color, ECastleTileColor::Yellow);
		TestEqual(TEXT("预览卡保留锁定数字"), CardPreview->GetDescriptor().Rarity, ECastleItemRarity::Rare);
		TestEqual(TEXT("真实预览替代线稿"), Placeholder->GetVisibility(), ESlateVisibility::Collapsed);
		Confirm->OnClicked.Broadcast();
		TestTrue(TEXT("WBP 确认后奖励已领取"), Reward->IsClaimed());
		TestNull(TEXT("领取后释放预览卡"), PreviewSlot->GetContent());
		FCastleBuildingDescriptor Card;
		if (TestTrue(TEXT("WBP 确认后卡牌可在快捷栏读取"), Backpack->TryGetItemAt(0, Card)))
		{
			TestEqual(TEXT("颜色选项提交实际牌面"), Card.Color, ECastleTileColor::Yellow);
			TestEqual(TEXT("入库数字保留锁定值"), Card.Rarity, ECastleItemRarity::Rare);
		}
		// 使用与房间组 19 相同的混合候选，在同一个选择器中切换普通房与功能房。
		auto* Ordinary = CastleItemTests::LoadDefinition(TEXT("NormalRoom"));
		auto* CustomPicker = CreateWidget<UCastleWildcardRoomPickerWidget>(Player, PickerClass);
		auto* CustomBackpack = NewObject<UCastleBackpackComponent>(World->GetGameInstance());
		const TArray<TObjectPtr<UCastleBuildingDefinition>> MixedPool{Ordinary, Definition};
		UCastlePendingRoomReward* CustomReward = nullptr;
		FCastleWildcardRoomSpec CustomSpec;
		if (!TestNotNull(TEXT("正式普通房定义"), Ordinary) || !TestNotNull(TEXT("完全自定义选择器"), CustomPicker)
			|| !TestTrue(TEXT("准备普通房和箭塔两种候选"), UCastleItemGrantLibrary::TryCreateWildcardReward(
				INVTEXT("完全自定义房间"), CustomSpec, CustomBackpack, MixedPool, CustomReward, Reason))
			|| !TestTrue(TEXT("挂载完全自定义候选"), CustomPicker->BindReward(CustomReward, Reason))) { return true; }
		CastChecked<UButton>(CustomPicker->GetWidgetFromName(TEXT("ClaimButton")))->OnClicked.Broadcast();
		auto* CustomDefinitions = CastChecked<UPanelWidget>(CustomPicker->GetWidgetFromName(TEXT("DefinitionChoices")));
		auto* CustomColors = CastChecked<UPanelWidget>(CustomPicker->GetWidgetFromName(TEXT("ColorChoices")));
		auto* CustomRarities = CastChecked<UPanelWidget>(CustomPicker->GetWidgetFromName(TEXT("RarityChoices")));
		auto* CustomPreview = CastChecked<USizeBox>(CustomPicker->GetWidgetFromName(TEXT("PreviewCardSlot")));
		CastChecked<UButton>(CustomColors->GetChildAt(1))->OnClicked.Broadcast();
		CastChecked<UButton>(CustomDefinitions->GetChildAt(0))->OnClicked.Broadcast();
		TestEqual(TEXT("普通房时稀有度行折叠"), CustomRarities->GetVisibility(), ESlateVisibility::Collapsed);
		const auto* OrdinaryPreview = Cast<UCastleShopCardWidget>(CustomPreview->GetContent());
		TestTrue(TEXT("普通房仅选完颜色即可预览，无稀有度"), OrdinaryPreview
			&& OrdinaryPreview->GetDescriptor().Definition == Ordinary
			&& OrdinaryPreview->GetDescriptor().Rarity == ECastleItemRarity::None);
		CastChecked<UButton>(CustomDefinitions->GetChildAt(1))->OnClicked.Broadcast();
		TestEqual(TEXT("切回功能房打开稀有度行"), CustomRarities->GetVisibility(), ESlateVisibility::Visible);
		if (!TestEqual(TEXT("完全自定义开放五档"), CustomRarities->GetChildrenCount(), 5)) { return true; }
		CastChecked<UButton>(CustomRarities->GetChildAt(4))->OnClicked.Broadcast();
		const auto* LegendaryPreview = Cast<UCastleShopCardWidget>(CustomPreview->GetContent());
		TestTrue(TEXT("选中传说后刷新功能房预览"), LegendaryPreview
			&& LegendaryPreview->GetDescriptor().Definition == Definition
			&& LegendaryPreview->GetDescriptor().Rarity == ECastleItemRarity::Legendary);

		return true;
	}));
	FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FFunctionLatentCommand>(CastlePIEAutomation::StopPIE()));
	return true;
}

#endif
