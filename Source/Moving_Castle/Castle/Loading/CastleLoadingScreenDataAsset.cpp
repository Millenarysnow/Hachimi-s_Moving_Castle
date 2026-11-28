#include "CastleLoadingScreenDataAsset.h"

#include "Engine/Font.h"
#include "Engine/Texture2D.h"

bool UCastleLoadingScreenDataAsset::Validate(FString& OutError) const
{
	OutError.Reset();
	if (Frames.Num() != FrameCount || !IsValid(Font) || !IsValid(Paper)
		|| FramesPerSecond != 24.0f || !FMath::IsFinite(MinimumDisplaySeconds) || MinimumDisplaySeconds <= 0.0f)
	{
		OutError = FString::Printf(TEXT("加载配置 %s 无效：需要 48 帧、有效的字体与纸纹、24 FPS 及正的最短展示时间。"), *GetPathName());
		return false;
	}

	FIntPoint Size = FIntPoint::ZeroValue;
	TSet<const UTexture2D*> UniqueFrames;
	for (int32 Index = 0; Index < FrameCount; ++Index)
	{
		const UTexture2D* Frame = Frames[Index];
		// 重复绑定一帧同样会破坏动画。以首帧尺寸为准核对整个序列。
		if (IsValid(Frame) && Index == 0)
		{
			Size = FIntPoint(Frame->GetSizeX(), Frame->GetSizeY());
		}
		if (!IsValid(Frame) || UniqueFrames.Contains(Frame) || Size.X <= 0 || Size.Y <= 0
			|| FIntPoint(Frame->GetSizeX(), Frame->GetSizeY()) != Size || Frame->GetNumMips() != 1
			|| !Frame->NeverStream || !Frame->SRGB || Frame->LODGroup != TEXTUREGROUP_UI
			|| Frame->CompressionSettings != TC_EditorIcon)
		{
			OutError = FString::Printf(TEXT("加载配置 %s 的第 %02d 帧 %s 缺失、重复，或纹理规格不符。"),
				*GetPathName(), Index + 1, *GetPathNameSafe(Frame));
			return false;
		}
		UniqueFrames.Add(Frame);
	}

	if (GameplayPreloadAssets.IsEmpty())
	{
		OutError = FString::Printf(TEXT("加载配置 %s 缺少游戏地图的显式预加载资源。"), *GetPathName());
		return false;
	}
	for (const FSoftObjectPath& Asset : GameplayPreloadAssets)
	{
		if (!Asset.IsAsset())
		{
			OutError = FString::Printf(TEXT("加载配置 %s 包含无效的预加载资源路径 %s。"), *GetPathName(), *Asset.ToString());
			return false;
		}
	}
	return true;
}
