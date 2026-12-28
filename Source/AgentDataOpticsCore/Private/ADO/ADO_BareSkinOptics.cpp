// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_BareSkinOptics.h"

#if ADO_WITH_BARE_SKIN_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "ImageCore.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "PreviewScene.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "UObject/GCObjectScopeGuard.h"
#if WITH_EDITOR
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialExpressionTextureBase.h"
#include "Materials/MaterialExpressionTextureSampleParameter.h"
#include "TextureCompiler.h"
#endif

namespace ADO_NS
{
	namespace BareSkinOpticsInternal
	{
		enum class ESkinZone : uint8
		{
			UpperChestShoulders = 0,
			UnderbustMidriff = 1,
			PelvisGroinGlutes = 2,
			UpperThighs = 3,
			MidBack = 4,
			Count = 5
		};

		static const TCHAR* GetSkinZoneName(ESkinZone Z)
		{
			switch (Z)
			{
			case ESkinZone::UpperChestShoulders: return TEXT("UpperChestShoulders");
			case ESkinZone::UnderbustMidriff:    return TEXT("UnderbustMidriff");
			case ESkinZone::PelvisGroinGlutes:   return TEXT("PelvisGroinGlutes");
			case ESkinZone::UpperThighs:         return TEXT("UpperThighs");
			case ESkinZone::MidBack:             return TEXT("MidBack");
			default:                             return TEXT("Unknown");
			}
		}

		static float ComputeHsvChroma(const FLinearColor& Lin)
		{
			// Evaluate HSV saturation in perceptual sRGB [0..1] so dark melanin-rich and pale porcelain
			// bare skin share consistent chromaticity bounds relative to achromatic grey underwear bakes.
			const float R = static_cast<float>(LinearToSrgbByte(FMath::Clamp(Lin.R, 0.0f, 1.0f))) / 255.0f;
			const float G = static_cast<float>(LinearToSrgbByte(FMath::Clamp(Lin.G, 0.0f, 1.0f))) / 255.0f;
			const float B = static_cast<float>(LinearToSrgbByte(FMath::Clamp(Lin.B, 0.0f, 1.0f))) / 255.0f;
			const float MaxC = FMath::Max3(R, G, B);
			const float MinC = FMath::Min3(R, G, B);
			if (MaxC <= 1.0e-3f)
			{
				return 0.0f;
			}
			return FMath::Clamp((MaxC - MinC) / MaxC, 0.0f, 1.0f);
		}

		static float AngleBetweenNormalsDeg(const FVector& A, const FVector& B)
		{
			const FVector NA = A.GetSafeNormal();
			const FVector NB = B.GetSafeNormal();
			if (NA.IsNearlyZero() || NB.IsNearlyZero())
			{
				return 0.0f;
			}
			const double Dot = FMath::Clamp(FVector::DotProduct(NA, NB), -1.0, 1.0);
			return static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(Dot)));
		}

		static bool NameMatchesUnderwearOrHiderKeyword(const FString& InName)
		{
			const FString Lower = InName.ToLower();
			return Lower.Contains(TEXT("underwear")) ||
				Lower.Contains(TEXT("bodyhider")) ||
				Lower.Contains(TEXT("body_hider")) ||
				Lower.Contains(TEXT("body hider")) ||
				Lower.Contains(TEXT("hidebody")) ||
				Lower.Contains(TEXT("hide_body")) ||
				Lower.Contains(TEXT("bramask")) ||
				Lower.Contains(TEXT("bra_mask")) ||
				Lower.Contains(TEXT("shortsmask")) ||
				Lower.Contains(TEXT("shorts_mask")) ||
				Lower.Contains(TEXT("modestymask")) ||
				Lower.Contains(TEXT("modesty_mask")) ||
				Lower.Contains(TEXT("censormask")) ||
				Lower.Contains(TEXT("censor_mask"));
		}

#if WITH_EDITOR
		struct FDecodedTextureBlock
		{
			int32 BlockX = 0;
			int32 BlockY = 0;
			FImage Image;
		};

		struct FDecodedCpuTexture
		{
			bool bValid = false;
			bool bSRGB = true;
			bool bNormalMap = false;
			TArray<FDecodedTextureBlock> Blocks;

			bool SampleUv(const FVector2f& UV, FLinearColor& OutLinear) const
			{
				if (!bValid || Blocks.Num() == 0 || !FMath::IsFinite(UV.X) || !FMath::IsFinite(UV.Y))
				{
					return false;
				}
				int32 TargetBlockX = FMath::FloorToInt(UV.X);
				int32 TargetBlockY = FMath::FloorToInt(UV.Y);
				const FDecodedTextureBlock* ChosenBlock = nullptr;
				if (Blocks.Num() > 1)
				{
					for (const FDecodedTextureBlock& Blk : Blocks)
					{
						if (Blk.BlockX == TargetBlockX && Blk.BlockY == TargetBlockY)
						{
							ChosenBlock = &Blk;
							break;
						}
					}
				}
				if (!ChosenBlock)
				{
					ChosenBlock = &Blocks[0];
				}
				const FImage& Img = ChosenBlock->Image;
				if (Img.SizeX <= 0 || Img.SizeY <= 0)
				{
					return false;
				}
				float LocalU = UV.X - FMath::FloorToFloat(UV.X);
				float LocalV = UV.Y - FMath::FloorToFloat(UV.Y);
				if (LocalU < 0.0f) LocalU += 1.0f;
				if (LocalV < 0.0f) LocalV += 1.0f;

				const int32 PX = FMath::Clamp(FMath::FloorToInt(LocalU * static_cast<float>(Img.SizeX)), 0, Img.SizeX - 1);
				const int32 PY = FMath::Clamp(FMath::FloorToInt(LocalV * static_cast<float>(Img.SizeY)), 0, Img.SizeY - 1);
				const TArrayView64<FLinearColor> View = FImageView(Img).AsRGBA32F();
				OutLinear = View[static_cast<int64>(PY) * Img.SizeX + PX];
				return true;
			}
		};

		static bool DecodeTextureSourceToLinearF32(UTexture2D* Tex, FDecodedCpuTexture& OutDecoded)
		{
			OutDecoded = FDecodedCpuTexture();
			if (!IsValid(Tex))
			{
				return false;
			}
			FTextureCompilingManager::Get().FinishCompilation({ Tex });
			FTextureSource& Src = Tex->Source;
			if (!Src.IsValid() || Src.GetNumMips() < 1)
			{
				return false;
			}
			OutDecoded.bNormalMap = (Tex->CompressionSettings == TC_Normalmap);
			OutDecoded.bSRGB = (Tex->SRGB != 0) && !OutDecoded.bNormalMap;

			const int32 NumBlocks = FMath::Max(1, Src.GetNumBlocks());
			for (int32 b = 0; b < NumBlocks; ++b)
			{
				FTextureSourceBlock BlkInfo;
				Src.GetBlock(b, BlkInfo);
				FImage RawImg;
				if (!Src.GetMipImage(RawImg, b, 0, 0))
				{
					continue;
				}
				if (RawImg.SizeX <= 0 || RawImg.SizeY <= 0 || RawImg.SizeX > 16384 || RawImg.SizeY > 16384)
				{
					continue;
				}
				// Override gamma space from owning UTexture so FImageCore converts sRGB <-> Linear accurately.
				RawImg.GammaSpace = OutDecoded.bSRGB ? EGammaSpace::sRGB : EGammaSpace::Linear;
				FDecodedTextureBlock& Dst = OutDecoded.Blocks.AddDefaulted_GetRef();
				Dst.BlockX = BlkInfo.BlockX;
				Dst.BlockY = BlkInfo.BlockY;
				RawImg.CopyTo(Dst.Image, ERawImageFormat::RGBA32F, EGammaSpace::Linear);
			}
			OutDecoded.bValid = (OutDecoded.Blocks.Num() > 0);
			return OutDecoded.bValid;
		}

		struct FSlotMaterialTextures
		{
			FLinearColor ConstantAlbedo = FLinearColor(0.42f, 0.28f, 0.22f, 1.0f);
			float ConstantRoughness = 0.45f;
			int32 AlbedoTexIdx = INDEX_NONE;
			int32 NormalTexIdx = INDEX_NONE;
			int32 RoughnessTexIdx = INDEX_NONE;
			int32 RoughnessChannel = 0; // 0=R, 1=G (UE5/MetaHuman SRMF packs Roughness in Green or Red depending on convention)
		};

		static void ExtractSlotTexturesForMaterial(
			UMaterialInterface* Mat,
			TMap<UTexture2D*, int32>& InOutTexCache,
			TArray<FDecodedCpuTexture>& InOutDecodedPool,
			FSlotMaterialTextures& OutSlot)
		{
			OutSlot = FSlotMaterialTextures();
			if (!IsValid(Mat))
			{
				return;
			}

			auto GetOrDecode = [&](UTexture2D* T) -> int32
			{
				if (!IsValid(T)) return INDEX_NONE;
				if (const int32* Found = InOutTexCache.Find(T))
				{
					return *Found;
				}
				FDecodedCpuTexture Dec;
				const int32 NewIdx = DecodeTextureSourceToLinearF32(T, Dec) ? InOutDecodedPool.Add(MoveTemp(Dec)) : INDEX_NONE;
				InOutTexCache.Add(T, NewIdx);
				return NewIdx;
			};

			// Authoritative UE 5.9 Editor graph pin check: when UMaterialEditorOnlyData is available, inspect
			// the exact expressions wired to BaseColor, Normal, and Roughness (resolving UMaterialInstance overrides).
			if (const UMaterial* BaseMat = Mat->GetMaterial())
			{
				if (const UMaterialEditorOnlyData* Ed = BaseMat->GetEditorOnlyData())
				{
					auto ResolveDirectPinTexture = [&](const UMaterialExpression* Expr) -> UTexture2D*
					{
						if (!IsValid(Expr)) return nullptr;
						if (const UMaterialExpressionTextureSampleParameter* ParamTex = Cast<UMaterialExpressionTextureSampleParameter>(Expr))
						{
							if (!ParamTex->ParameterName.IsNone())
							{
								UTexture* OverriddenTex = nullptr;
								if (Mat->GetTextureParameterValue(FHashedMaterialParameterInfo(ParamTex->ParameterName), OverriddenTex) && OverriddenTex)
								{
									if (UTexture2D* T2D = Cast<UTexture2D>(OverriddenTex))
									{
										return T2D;
									}
								}
							}
							return Cast<UTexture2D>(ParamTex->Texture);
						}
						if (const UMaterialExpressionTextureBase* BaseTex = Cast<UMaterialExpressionTextureBase>(Expr))
						{
							return Cast<UTexture2D>(BaseTex->Texture);
						}
						return nullptr;
					};

					if (UTexture2D* DirectBC = ResolveDirectPinTexture(Ed->BaseColor.Expression))
					{
						OutSlot.AlbedoTexIdx = GetOrDecode(DirectBC);
					}
					if (UTexture2D* DirectN = ResolveDirectPinTexture(Ed->Normal.Expression))
					{
						OutSlot.NormalTexIdx = GetOrDecode(DirectN);
					}
					if (UTexture2D* DirectR = ResolveDirectPinTexture(Ed->Roughness.Expression))
					{
						OutSlot.RoughnessTexIdx = GetOrDecode(DirectR);
						// OutputIndex: 0=RGB(R), 1=R, 2=G (MetaHuman SRMF / ORM), 3=B
						OutSlot.RoughnessChannel = (Ed->Roughness.OutputIndex == 2) ? 1 : 0;
					}
				}
			}

			// Check vector parameters for fallback constant skin tint
			TArray<FMaterialParameterInfo> VecInfos;
			TArray<FGuid> VecIds;
			Mat->GetAllVectorParameterInfo(VecInfos, VecIds);
			for (const FMaterialParameterInfo& Info : VecInfos)
			{
				const FString Low = Info.Name.ToString().ToLower();
				if (Low.Contains(TEXT("basecolor")) || Low.Contains(TEXT("albedo")) || Low.Contains(TEXT("tint")) || Low.Contains(TEXT("skincolor")))
				{
					FLinearColor Val;
					if (Mat->GetVectorParameterValue(FHashedMaterialParameterInfo(Info), Val))
					{
						OutSlot.ConstantAlbedo = Val;
						break;
					}
				}
			}

			TArray<FMaterialParameterInfo> ScalarInfos;
			TArray<FGuid> ScalarIds;
			Mat->GetAllScalarParameterInfo(ScalarInfos, ScalarIds);
			for (const FMaterialParameterInfo& Info : ScalarInfos)
			{
				const FString Low = Info.Name.ToString().ToLower();
				if (Low.Equals(TEXT("roughness")) || Low.Contains(TEXT("base_roughness")) || Low.Contains(TEXT("skinroughness")))
				{
					float Val = 0.45f;
					if (Mat->GetScalarParameterValue(FHashedMaterialParameterInfo(Info), Val))
					{
						OutSlot.ConstantRoughness = FMath::Clamp(Val, 0.0f, 1.0f);
						break;
					}
				}
			}

			TArray<FMaterialParameterInfo> TexInfos;
			TArray<FGuid> TexIds;
			Mat->GetAllTextureParameterInfo(TexInfos, TexIds);
			for (const FMaterialParameterInfo& Info : TexInfos)
			{
				UTexture* RawTex = nullptr;
				if (!Mat->GetTextureParameterValue(FHashedMaterialParameterInfo(Info), RawTex) || !RawTex)
				{
					continue;
				}
				UTexture2D* Tex2D = Cast<UTexture2D>(RawTex);
				if (!Tex2D) continue;
				const FString LowParam = Info.Name.ToString().ToLower();
				const FString LowAsset = Tex2D->GetName().ToLower();
				if (LowParam.Contains(TEXT("micro")) || LowParam.Contains(TEXT("detail")) || LowParam.Contains(TEXT("cavity")))
				{
					continue;
				}

				if (OutSlot.NormalTexIdx == INDEX_NONE &&
					(Tex2D->CompressionSettings == TC_Normalmap || LowParam.Contains(TEXT("normal")) || LowAsset.EndsWith(TEXT("_n"))))
				{
					OutSlot.NormalTexIdx = GetOrDecode(Tex2D);
				}
				else if (OutSlot.RoughnessTexIdx == INDEX_NONE &&
					(LowParam.Contains(TEXT("srmf")) || LowParam.Contains(TEXT("rough")) || LowParam.Contains(TEXT("orm")) ||
					 LowAsset.Contains(TEXT("srmf")) || LowAsset.Contains(TEXT("rough")) || LowAsset.Contains(TEXT("orm"))))
				{
					OutSlot.RoughnessTexIdx = GetOrDecode(Tex2D);
					// MetaHuman SRMF: S=R, R=G, M=B, F=A; ORM: O=R, R=G, M=B; standalone Roughness: R=R (with R==G==B on greyscale)
					OutSlot.RoughnessChannel = (LowParam.Contains(TEXT("srmf")) || LowParam.Contains(TEXT("orm")) ||
						LowAsset.Contains(TEXT("srmf")) || LowAsset.Contains(TEXT("orm"))) ? 1 : 0;
				}
				else if (OutSlot.AlbedoTexIdx == INDEX_NONE &&
					Tex2D->SRGB != 0 &&
					Tex2D->CompressionSettings != TC_Normalmap &&
					Tex2D->CompressionSettings != TC_Masks &&
					Tex2D->CompressionSettings != TC_Grayscale &&
					(LowParam.Contains(TEXT("color")) || LowParam.Contains(TEXT("albedo")) || LowParam.Contains(TEXT("diffuse")) ||
					 LowParam.Contains(TEXT("skin")) || !NameMatchesUnderwearOrHiderKeyword(LowParam)))
				{
					OutSlot.AlbedoTexIdx = GetOrDecode(Tex2D);
				}
			}

			// Fallback to GetUsedTextures for direct UMaterial TextureSample nodes without parameter names
			if (OutSlot.AlbedoTexIdx == INDEX_NONE || OutSlot.NormalTexIdx == INDEX_NONE || OutSlot.RoughnessTexIdx == INDEX_NONE)
			{
				TArray<UTexture*> UsedTextures;
				Mat->GetUsedTextures(UsedTextures);
				for (UTexture* RawTex : UsedTextures)
				{
					UTexture2D* Tex2D = Cast<UTexture2D>(RawTex);
					if (!Tex2D) continue;
					const FString LowAsset = Tex2D->GetName().ToLower();
					if (LowAsset.Contains(TEXT("default")) || LowAsset.Contains(TEXT("micro")) || LowAsset.Contains(TEXT("detail")))
					{
						continue;
					}
					if (OutSlot.NormalTexIdx == INDEX_NONE && (Tex2D->CompressionSettings == TC_Normalmap || LowAsset.EndsWith(TEXT("_n")) || LowAsset.Contains(TEXT("normal"))))
					{
						OutSlot.NormalTexIdx = GetOrDecode(Tex2D);
					}
					else if (OutSlot.RoughnessTexIdx == INDEX_NONE && !Tex2D->SRGB &&
						(LowAsset.Contains(TEXT("srmf")) || LowAsset.Contains(TEXT("rough")) || LowAsset.Contains(TEXT("orm"))))
					{
						OutSlot.RoughnessTexIdx = GetOrDecode(Tex2D);
						OutSlot.RoughnessChannel = (LowAsset.Contains(TEXT("srmf")) || LowAsset.Contains(TEXT("orm"))) ? 1 : 0;
					}
					else if (OutSlot.AlbedoTexIdx == INDEX_NONE && Tex2D->SRGB)
					{
						OutSlot.AlbedoTexIdx = GetOrDecode(Tex2D);
					}
				}
			}
		}
#endif // WITH_EDITOR

		struct FSkinOrthoGrid
		{
			int32 Res = 0;
			FVector CamLoc = FVector::ZeroVector;
			FVector CamFwd = FVector::ForwardVector;
			FVector CamRight = FVector::RightVector;
			FVector CamUp = FVector::UpVector;
			float OrthoWidth = 100.0f;

			TArray<uint8> ValidMask;
			TArray<float> DepthCm;
			TArray<FVector> WorldPos;
			TArray<FLinearColor> BaseColor;
			TArray<FVector> ShadingNormals;
			TArray<FVector> SmoothGeoNormals;
			TArray<float> Roughness;
			TArray<uint8> ZoneId;
		};

		static void BuildSmoothGeometricMeshCopy(
			const FActualGpuMeshReadbackData& Src,
			FActualGpuMeshReadbackData& OutSmoothGeo)
		{
			OutSmoothGeo = Src;
			const int32 NumV = OutSmoothGeo.WorldPositions.Num();
			if (NumV < 3 || OutSmoothGeo.Indices.Num() < 3)
			{
				return;
			}

			// 27-neighbor distance-verified vertex weld so UV0 seam splits don't create fake geometric normal creases!
			constexpr double WeldTolCm = 0.03;
			constexpr double WeldTolSq = WeldTolCm * WeldTolCm;
			constexpr double CellSizeCm = 0.15;
			TMap<FInt64Vector, TArray<int32>> CellBuckets;
			TArray<int32> CanonIdx;
			CanonIdx.Init(INDEX_NONE, NumV);

			auto ToCell = [](const FVector& P) -> FInt64Vector
			{
				return FInt64Vector(
					FMath::FloorToInt64(P.X / CellSizeCm),
					FMath::FloorToInt64(P.Y / CellSizeCm),
					FMath::FloorToInt64(P.Z / CellSizeCm));
			};

			for (int32 v = 0; v < NumV; ++v)
			{
				if (OutSmoothGeo.ValidSectionVertexMask.IsValidIndex(v) && !OutSmoothGeo.ValidSectionVertexMask[v])
				{
					continue;
				}
				const FVector& P = OutSmoothGeo.WorldPositions[v];
				if (!FMath::IsFinite(P.X) || !FMath::IsFinite(P.Y) || !FMath::IsFinite(P.Z))
				{
					continue;
				}
				const FInt64Vector C = ToCell(P);
				int32 FoundCanon = INDEX_NONE;
				for (int32 dz = -1; dz <= 1 && FoundCanon == INDEX_NONE; ++dz)
				{
					for (int32 dy = -1; dy <= 1 && FoundCanon == INDEX_NONE; ++dy)
					{
						for (int32 dx = -1; dx <= 1 && FoundCanon == INDEX_NONE; ++dx)
						{
							if (const TArray<int32>* Bucket = CellBuckets.Find(FInt64Vector(C.X + dx, C.Y + dy, C.Z + dz)))
							{
								for (int32 Cand : *Bucket)
								{
									if (FVector::DistSquared(P, OutSmoothGeo.WorldPositions[Cand]) <= WeldTolSq)
									{
										FoundCanon = Cand;
										break;
									}
								}
							}
						}
					}
				}
				if (FoundCanon == INDEX_NONE)
				{
					FoundCanon = v;
					CellBuckets.FindOrAdd(C).Add(v);
				}
				CanonIdx[v] = FoundCanon;
			}

			TArray<FVector> AccumN;
			AccumN.Init(FVector::ZeroVector, NumV);
			const int32 NumTris = OutSmoothGeo.Indices.Num() / 3;
			for (int32 t = 0; t < NumTris; ++t)
			{
				const uint32 I0 = OutSmoothGeo.Indices[t * 3 + 0];
				const uint32 I1 = OutSmoothGeo.Indices[t * 3 + 1];
				const uint32 I2 = OutSmoothGeo.Indices[t * 3 + 2];
				if (I0 >= static_cast<uint32>(NumV) || I1 >= static_cast<uint32>(NumV) || I2 >= static_cast<uint32>(NumV))
				{
					continue;
				}
				if (CanonIdx[I0] == INDEX_NONE || CanonIdx[I1] == INDEX_NONE || CanonIdx[I2] == INDEX_NONE)
				{
					continue;
				}
				// UE 5.9 left-handed outward normal: Cross(P2 - P0, P1 - P0), oriented to agree with authored vertex normal
				FVector AreaN = FVector::CrossProduct(
					OutSmoothGeo.WorldPositions[I2] - OutSmoothGeo.WorldPositions[I0],
					OutSmoothGeo.WorldPositions[I1] - OutSmoothGeo.WorldPositions[I0]);
				if (Src.WorldNormals.IsValidIndex(I0) && Src.WorldNormals.IsValidIndex(I1) && Src.WorldNormals.IsValidIndex(I2))
				{
					const FVector AvgV = Src.WorldNormals[I0] + Src.WorldNormals[I1] + Src.WorldNormals[I2];
					if (FVector::DotProduct(AreaN, AvgV) < 0.0)
					{
						AreaN = -AreaN;
					}
				}
				AccumN[CanonIdx[I0]] += AreaN;
				AccumN[CanonIdx[I1]] += AreaN;
				AccumN[CanonIdx[I2]] += AreaN;
			}

			OutSmoothGeo.WorldNormals.SetNum(NumV);
			for (int32 v = 0; v < NumV; ++v)
			{
				const int32 CIdx = CanonIdx[v];
				const FVector N = (CIdx != INDEX_NONE) ? AccumN[CIdx].GetSafeNormal() : FVector::ZeroVector;
				OutSmoothGeo.WorldNormals[v] = !N.IsNearlyZero()
					? N
					: (Src.WorldNormals.IsValidIndex(v) ? Src.WorldNormals[v].GetSafeNormal() : FVector::UpVector);
			}
		}

		static bool ComposeBareSkinDiagnosticStripPng(
			const FString& OutputPath,
			const FSkinOrthoGrid& FrontGrid,
			const FSkinOrthoGrid& BackGrid,
			const FBareSkinOpticsReport& Report,
			float MaxAllowedHorizonNormalStepDeg)
		{
			const int32 PanelRes = FMath::Max(FrontGrid.Res, 128);
			const int32 HeaderH = 34;
			const int32 FooterH = 38;
			const int32 CanvasW = PanelRes * 4;
			const int32 CanvasH = HeaderH + PanelRes + FooterH;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(18, 20, 25, 255), CanvasW * CanvasH);

			// Header banners
			for (int32 y = 0; y < HeaderH; ++y)
			{
				for (int32 x = 0; x < CanvasW; ++x)
				{
					Canvas[y * CanvasW + x] = FColor(28, 31, 38, 255);
				}
			}
			const int32 HdrScale = (PanelRes >= 320) ? 2 : 1;
			const int32 HdrY = (HdrScale == 2) ? 10 : 13;
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("1: FRONT UNLIT BASECOLOR"), 10, HdrY, FColor(225, 232, 245, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("2: BACK & CHROMA PURITY"), PanelRes + 10, HdrY, FColor(225, 232, 245, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("3: NORMAL & ROUGH SEAMS"), PanelRes * 2 + 10, HdrY, FColor(255, 215, 130, 255), HdrScale);
			DrawBitmapText(Canvas, CanvasW, CanvasH, TEXT("4: 5-ZONE SKIN TELEMETRY"), PanelRes * 3 + 10, HdrY, FColor(160, 235, 205, 255), HdrScale);

			// Panel 1 (Front Unlit BaseColor) & Panel 2 (Back Unlit BaseColor + grey-underwear alert tint)
			auto BlitBaseColorGrid = [&](const FSkinOrthoGrid& Grid, int32 PanelOffsetX, bool bHighlightChromaDrop)
			{
				if (Grid.Res != PanelRes || Grid.ValidMask.Num() != PanelRes * PanelRes) return;
				for (int32 y = 0; y < PanelRes; ++y)
				{
					for (int32 x = 0; x < PanelRes; ++x)
					{
						const int32 pi = y * PanelRes + x;
						const int32 DstIdx = (HeaderH + y) * CanvasW + (PanelOffsetX + x);
						if (!Grid.ValidMask[pi])
						{
							Canvas[DstIdx] = FColor(22, 25, 31, 255);
							continue;
						}
						const FLinearColor& Lin = Grid.BaseColor[pi];
						FColor Col(
							LinearToSrgbByte(FMath::Clamp(Lin.R, 0.0f, 1.0f)),
							LinearToSrgbByte(FMath::Clamp(Lin.G, 0.0f, 1.0f)),
							LinearToSrgbByte(FMath::Clamp(Lin.B, 0.0f, 1.0f)),
							255);
						if (bHighlightChromaDrop && Report.ReferenceSkinChroma >= 0.12f && Grid.ZoneId[pi] == static_cast<uint8>(ESkinZone::PelvisGroinGlutes))
						{
							const float PxChroma = ComputeHsvChroma(Lin);
							if (PxChroma < Report.ReferenceSkinChroma * 0.48f)
							{
								// Subtle magenta checker highlight on baked grey underwear pixels
								if (((x + y) & 3) == 0)
								{
									Col = FColor(245, 70, 185, 255);
								}
							}
						}
						Canvas[DstIdx] = Col;
					}
				}
			};
			BlitBaseColorGrid(FrontGrid, 0, false);
			BlitBaseColorGrid(BackGrid, PanelRes, true);

			// Panel 3: Residual Micro-Normal & Roughness Impression Heatmap (Front)
			if (FrontGrid.Res == PanelRes && FrontGrid.ValidMask.Num() == PanelRes * PanelRes)
			{
				const float NormCeil = FMath::Max(MaxAllowedHorizonNormalStepDeg * 1.4f, 18.0f);
				for (int32 y = 0; y < PanelRes; ++y)
				{
					for (int32 x = 0; x < PanelRes; ++x)
					{
						const int32 pi = y * PanelRes + x;
						const int32 DstIdx = (HeaderH + y) * CanvasW + (PanelRes * 2 + x);
						if (!FrontGrid.ValidMask[pi])
						{
							Canvas[DstIdx] = FColor(20, 22, 28, 255);
							continue;
						}
						float MaxResidualStep = 0.0f;
						float MaxRoughJump = 0.0f;
						const int32 Offsets[2][2] = { { 1, 0 }, { 0, 1 } };
						for (int32 d = 0; d < 2; ++d)
						{
							const int32 nx = x + Offsets[d][0];
							const int32 ny = y + Offsets[d][1];
							if (nx >= PanelRes || ny >= PanelRes) continue;
							const int32 ni = ny * PanelRes + nx;
							if (!FrontGrid.ValidMask[ni]) continue;
							if (FMath::Abs(FrontGrid.DepthCm[ni] - FrontGrid.DepthCm[pi]) > 1.2f) continue;
							const float GeoStep = AngleBetweenNormalsDeg(FrontGrid.SmoothGeoNormals[pi], FrontGrid.SmoothGeoNormals[ni]);
							const float ShadeStep = AngleBetweenNormalsDeg(FrontGrid.ShadingNormals[pi], FrontGrid.ShadingNormals[ni]);
							MaxResidualStep = FMath::Max(MaxResidualStep, FMath::Max(0.0f, ShadeStep - GeoStep));
							if (FrontGrid.Roughness[pi] >= 0.0f && FrontGrid.Roughness[ni] >= 0.0f)
							{
								MaxRoughJump = FMath::Max(MaxRoughJump, FMath::Abs(FrontGrid.Roughness[ni] - FrontGrid.Roughness[pi]));
							}
						}
						const float CombinedScore = FMath::Clamp(
							FMath::Max(MaxResidualStep / NormCeil, MaxRoughJump / 0.25f),
							0.0f, 1.0f);
						Canvas[DstIdx] = ColorFromMillimetersRamp(CombinedScore * 35.0f, 35.0f);
					}
				}
			}

			// Panel 4: 5-Zone Chroma & Roughness Bar Chart
			const int32 P4X = PanelRes * 3;
			int32 CursorY = HeaderH + 16;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("STATUS: %s"), Report.bPassed ? TEXT("PASS") : *Report.FailureCode),
				P4X + 12, CursorY,
				Report.bPassed ? FColor(95, 235, 145, 255) : FColor(255, 95, 95, 255), 1);
			CursorY += 16;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("PELVIS/SKIN CHROMA: %.2f  ALBEDO dE: %.3f"), Report.PelvisToSkinChromaRatio, Report.PelvisToSkinAlbedoDelta),
				P4X + 12, CursorY, FColor(215, 222, 235, 255), 1);
			CursorY += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("HORIZON SEAM: %.1f deg / dR=%.2f"), Report.MaxGarmentHorizonNormalStepDeg, Report.MaxGarmentHorizonRoughnessStep),
				P4X + 12, CursorY, FColor(255, 210, 125, 255), 1);
			CursorY += 14;
			DrawBitmapText(Canvas, CanvasW, CanvasH,
				FString::Printf(TEXT("STUCCO PEAK: %.1f deg (MED %.1f deg)"), Report.MaxSubZoneNormalStuccoDeg, Report.MedianSubZoneNormalRoughnessDeg),
				P4X + 12, CursorY, FColor(175, 215, 250, 255), 1);
			CursorY += 22;

			const int32 BarMaxW = FMath::Max(60, PanelRes - 150);
			for (const FBareSkinZoneMetric& ZM : Report.ZoneMetrics)
			{
				if (CursorY + 34 > HeaderH + PanelRes - 8) break;
				const FString ShortZone = ZM.ZoneName.Left(16);
				DrawBitmapText(Canvas, CanvasW, CanvasH,
					FString::Printf(TEXT("%-16s C=%.2f R=%.2f"), *ShortZone, ZM.MeanHsvChroma, FMath::Max(0.0f, ZM.MeanRoughness)),
					P4X + 12, CursorY, FColor(220, 228, 240, 255), 1);
				CursorY += 11;

				const int32 ChromaW = FMath::Clamp(FMath::RoundToInt(ZM.MeanHsvChroma * static_cast<float>(BarMaxW)), 2, BarMaxW);
				const FColor BarCol = (ZM.ZoneName.Contains(TEXT("Pelvis")) && Report.PelvisToSkinChromaRatio < 0.48f && Report.ReferenceSkinChroma >= 0.12f)
					? FColor(245, 85, 130, 255)
					: FColor(95, 205, 165, 255);
				for (int32 by = 0; by < 8; ++by)
				{
					for (int32 bx = 0; bx < ChromaW; ++bx)
					{
						Canvas[(CursorY + by) * CanvasW + (P4X + 12 + bx)] = BarCol;
					}
				}
				DrawRectOutline(Canvas, CanvasW, CanvasH, P4X + 12, CursorY, P4X + 12 + BarMaxW, CursorY + 8, FColor(65, 75, 92, 255), 1);
				CursorY += 18;
			}

			// Panel dividers
			for (int32 p = 1; p < 4; ++p)
			{
				DrawLineSegment(Canvas, CanvasW, CanvasH, PanelRes * p, 0, PanelRes * p, HeaderH + PanelRes, FColor(55, 62, 75, 255), 2);
			}

			// Auto-fit footer text scale so text never clips right border
			const FString Footer = FString::Printf(
				TEXT("ADO BARE SKIN PURITY | %s | ChromaRatio=%.2f AlbedoDelta=%.3f HorizonNorm=%.1fdeg RoughStep=%.2f Stucco=%.1fdeg | %s"),
				*Report.TargetName,
				Report.PelvisToSkinChromaRatio,
				Report.PelvisToSkinAlbedoDelta,
				Report.MaxGarmentHorizonNormalStepDeg,
				Report.MaxGarmentHorizonRoughnessStep,
				Report.MaxSubZoneNormalStuccoDeg,
				Report.bPassed ? TEXT("PASS") : *Report.FailureCode);
			const int32 FooterScale = (Footer.Len() * 12 + 28 <= CanvasW) ? 2 : 1;
			DrawBitmapText(Canvas, CanvasW, CanvasH, Footer, 12, HeaderH + PanelRes + 11,
				Report.bPassed ? FColor(135, 240, 170, 255) : FColor(255, 125, 125, 255), FooterScale);

			return SaveColorBufferToPng(OutputPath, CanvasW, CanvasH, Canvas);
		}
	}

	FBareSkinOpticsReport AuditCharacterBareSkinAndTexturePurity(
		UObject* TargetActorOrComponent,
		const FBareSkinOpticsConfig& Config)
	{
		using namespace BareSkinOpticsInternal;

		FBareSkinOpticsReport Report;
		if (!IsValid(TargetActorOrComponent) ||
			TargetActorOrComponent->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject))
		{
			Report.FailureCode = TEXT("BARE_SKIN_INVALID_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO BareSkinOptics] Invalid or null TargetActorOrComponent.");
			return Report;
		}

		Report.TargetName = TargetActorOrComponent->GetName();

		TUniquePtr<FPreviewScene> TempPreviewScene;
		TArray<UPrimitiveComponent*> SkinComps;
		USkinnedMeshComponent* PrimarySkinned = nullptr;

		if (AActor* Act = Cast<AActor>(TargetActorOrComponent))
		{
			TArray<UPrimitiveComponent*> AllPrims;
			CollectActorHierarchyPrimitiveComponents(Act, AllPrims, true);
			TArray<UPrimitiveComponent*> RankZeroSkin;
			TArray<UPrimitiveComponent*> AllValidMeshPrims;
			for (UPrimitiveComponent* P : AllPrims)
			{
				if (!IsValid(P) || !P->IsVisible()) continue;
				if (IsChaosClothComponent(P)) continue;
				const USkinnedMeshComponent* SkC = Cast<USkinnedMeshComponent>(P);
				const UStaticMeshComponent* StC = Cast<UStaticMeshComponent>(P);
				if (SkC && !SkC->GetSkinnedAsset()) continue;
				if (StC && !StC->GetStaticMesh()) continue;
				if (!SkC && !StC) continue;

				AllValidMeshPrims.Add(P);
				if (ClassifyComponentLayerRank(P) == 0)
				{
					RankZeroSkin.Add(P);
				}
			}
			SkinComps = (RankZeroSkin.Num() > 0) ? MoveTemp(RankZeroSkin) : MoveTemp(AllValidMeshPrims);
		}
		else if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(TargetActorOrComponent))
		{
			SkinComps.Add(Prim);
		}
		else if (USkeletalMesh* RawSkelMesh = Cast<USkeletalMesh>(TargetActorOrComponent))
		{
			TempPreviewScene = MakeUnique<FPreviewScene>(FPreviewScene::ConstructionValues().SetCreateDefaultLighting(false));
			USkeletalMeshComponent* TempComp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			TempComp->SetSkeletalMesh(RawSkelMesh);
			TempPreviewScene->AddComponent(TempComp, FTransform::Identity);
			TempComp->RefreshBoneTransforms(nullptr);
			SkinComps.Add(TempComp);
		}
		else if (UStaticMesh* RawStaticMesh = Cast<UStaticMesh>(TargetActorOrComponent))
		{
			TempPreviewScene = MakeUnique<FPreviewScene>(FPreviewScene::ConstructionValues().SetCreateDefaultLighting(false));
			UStaticMeshComponent* TempComp = NewObject<UStaticMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			TempComp->SetStaticMesh(RawStaticMesh);
			TempPreviewScene->AddComponent(TempComp, FTransform::Identity);
			SkinComps.Add(TempComp);
		}

		if (SkinComps.Num() == 0)
		{
			Report.FailureCode = TEXT("BARE_SKIN_INVALID_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = FString::Printf(TEXT("[ADO BareSkinOptics] No inspectable mesh components found on '%s'."), *Report.TargetName);
			return Report;
		}

		for (UPrimitiveComponent* P : SkinComps)
		{
			if (USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(P))
			{
				if (!PrimarySkinned || !Sk->LeaderPoseComponent.IsValid())
				{
					PrimarySkinned = Sk;
					if (!Sk->LeaderPoseComponent.IsValid()) break;
				}
			}
		}

		Report.InspectedSkinComponentCount = SkinComps.Num();
		bool bHasFallbackMat = false;
		TSet<FString> SeenActiveParams;

		for (UPrimitiveComponent* Comp : SkinComps)
		{
			if (CheckComponentHasFallbackOrInvalidMaterial(Comp))
			{
				bHasFallbackMat = true;
			}
			const int32 NumSlots = Comp->GetNumMaterials();
			Report.InspectedMaterialSlotCount += FMath::Max(0, NumSlots);
			for (int32 SlotIdx = 0; SlotIdx < NumSlots; ++SlotIdx)
			{
				UMaterialInterface* Mat = Comp->GetMaterial(SlotIdx);
				if (!IsValid(Mat)) continue;

#if WITH_EDITOR
				TSet<FString> DisabledUnderwearGroups;
#endif

#if WITH_EDITORONLY_DATA
				TArray<FMaterialParameterInfo> SwitchInfos;
				TArray<FGuid> SwitchIds;
				Mat->GetAllStaticSwitchParameterInfo(SwitchInfos, SwitchIds);
				for (const FMaterialParameterInfo& Info : SwitchInfos)
				{
					const FString ParamStr = Info.Name.ToString();
					if (!NameMatchesUnderwearOrHiderKeyword(ParamStr)) continue;
					bool bVal = false;
					FGuid ExprGuid;
					if (Mat->GetStaticSwitchParameterValue(FHashedMaterialParameterInfo(Info), bVal, ExprGuid))
					{
						if (bVal)
						{
							const FString Tag = FString::Printf(TEXT("%s[%d].%s=true"), *Comp->GetName(), SlotIdx, *ParamStr);
							if (!SeenActiveParams.Contains(Tag))
							{
								SeenActiveParams.Add(Tag);
								Report.ActiveUnderwearOrBodyHiderParams.Add(Tag);
							}
						}
#if WITH_EDITOR
						else
						{
							DisabledUnderwearGroups.Add(ParamStr.ToLower());
						}
#endif
					}
				}
#endif // WITH_EDITORONLY_DATA

				TArray<FMaterialParameterInfo> ScalarInfos;
				TArray<FGuid> ScalarIds;
				Mat->GetAllScalarParameterInfo(ScalarInfos, ScalarIds);
				for (const FMaterialParameterInfo& Info : ScalarInfos)
				{
					const FString ParamStr = Info.Name.ToString();
					if (!NameMatchesUnderwearOrHiderKeyword(ParamStr)) continue;
					float Val = 0.0f;
					if (Mat->GetScalarParameterValue(FHashedMaterialParameterInfo(Info), Val))
					{
						if (Val > 0.05f)
						{
							const FString Tag = FString::Printf(TEXT("%s[%d].%s=%.3f"), *Comp->GetName(), SlotIdx, *ParamStr, Val);
							if (!SeenActiveParams.Contains(Tag))
							{
								SeenActiveParams.Add(Tag);
								Report.ActiveUnderwearOrBodyHiderParams.Add(Tag);
							}
						}
#if WITH_EDITOR
						else
						{
							DisabledUnderwearGroups.Add(ParamStr.ToLower());
						}
#endif
					}
				}

#if WITH_EDITOR
				// Check texture parameters (e.g. Underwear_Mask) only when no corresponding scalar/switch disabled it
				if (DisabledUnderwearGroups.Num() == 0)
				{
					TArray<FMaterialParameterInfo> TexInfos;
					TArray<FGuid> TexIds;
					Mat->GetAllTextureParameterInfo(TexInfos, TexIds);
					for (const FMaterialParameterInfo& Info : TexInfos)
					{
						const FString ParamStr = Info.Name.ToString();
						if (!NameMatchesUnderwearOrHiderKeyword(ParamStr)) continue;
						UTexture* RawTex = nullptr;
						if (Mat->GetTextureParameterValue(FHashedMaterialParameterInfo(Info), RawTex) && RawTex)
						{
							if (UTexture2D* Tex2D = Cast<UTexture2D>(RawTex))
							{
								FDecodedCpuTexture MaskDec;
								if (DecodeTextureSourceToLinearF32(Tex2D, MaskDec) && MaskDec.Blocks.Num() > 0)
								{
									const FImage& Img = MaskDec.Blocks[0].Image;
									const TArrayView64<FLinearColor> View = FImageView(Img).AsRGBA32F();
									float MinV = 1.0f, MaxV = 0.0f;
									const int64 Step = FMath::Max<int64>(1, View.Num() / 4096);
									for (int64 idx = 0; idx < View.Num(); idx += Step)
									{
										const float Lum = FMath::Max3(View[idx].R, View[idx].G, View[idx].B);
										MinV = FMath::Min(MinV, Lum);
										MaxV = FMath::Max(MaxV, Lum);
									}
									if (MaxV > 0.35f && (MaxV - MinV) > 0.25f)
									{
										const FString Tag = FString::Printf(TEXT("%s[%d].%s=%s"), *Comp->GetName(), SlotIdx, *ParamStr, *Tex2D->GetName());
										if (!SeenActiveParams.Contains(Tag))
										{
											SeenActiveParams.Add(Tag);
											Report.ActiveUnderwearOrBodyHiderParams.Add(Tag);
										}
									}
								}
							}
						}
					}
				}
#endif
			}
		}

		const int32 SafeRes = FMath::Clamp(Config.Resolution, 128, 1024);
		UWorld* CaptureWorld = SkinComps[0]->GetWorld();
		FCaptureSession Session(CaptureWorld, SafeRes, /*bInEnableHardwareRhi=*/true);
		Session.PrepareFrameForComponents(SkinComps);

		TArray<const FActualGpuMeshReadbackData*> RawMeshes;
		TArray<FActualGpuMeshReadbackData> SmoothGeoStorage;
		TArray<UPrimitiveComponent*> ValidGeomComps;
		for (UPrimitiveComponent* Comp : SkinComps)
		{
			const FActualGpuMeshReadbackData* G = Session.GetOrReadGeometry(Comp);
			if (G && G->WorldPositions.Num() >= 3 && G->Indices.Num() >= 3)
			{
				RawMeshes.Add(G);
				ValidGeomComps.Add(Comp);
			}
		}

		if (RawMeshes.Num() == 0)
		{
			Report.FailureCode = TEXT("BARE_SKIN_INVALID_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = FString::Printf(TEXT("[ADO BareSkinOptics] Failed to read skin geometry on '%s'."), *Report.TargetName);
			return Report;
		}

		SmoothGeoStorage.SetNum(RawMeshes.Num());
		TArray<const FActualGpuMeshReadbackData*> SmoothGeoPtrs;
		for (int32 m = 0; m < RawMeshes.Num(); ++m)
		{
			BuildSmoothGeometricMeshCopy(*RawMeshes[m], SmoothGeoStorage[m]);
			SmoothGeoPtrs.Add(&SmoothGeoStorage[m]);
		}

		// Derive pose- & rig-invariant anatomical frame (UpAxis, LeftAxis, FwdAxis) with RefPose forward-polarity verification
		FIntrinsicCharacterFrame CharFrame;
		CharFrame.Origin = SkinComps[0]->GetComponentLocation();
		CharFrame.UpAxis = FVector::UpVector;
		CharFrame.LeftAxis = FVector::ForwardVector;
		CharFrame.FwdAxis = FVector::RightVector;
		FHumanoidSkeletonLandmarks LM;
		if (PrimarySkinned)
		{
			CharFrame = DeriveIntrinsicCharacterFrame(PrimarySkinned, /*bAllowRefPoseFallback=*/true);
			ResolveHumanoidSkeletonLandmarks(PrimarySkinned, LM, /*bAllowRefPoseFallback=*/true);
		}
		FVector UpAxis = CharFrame.UpAxis;
		FVector LeftAxis = CharFrame.LeftAxis;
		FVector FwdAxis = CharFrame.FwdAxis;

		// Compute full mesh bounds along anatomical axes
		double MinZ = 1.0e18, MaxZ = -1.0e18;
		double MinLat = 1.0e18, MaxLat = -1.0e18;
		double MinFwd = 1.0e18, MaxFwd = -1.0e18;
		FVector CentroidAccum = FVector::ZeroVector;
		int64 TotalValidV = 0;
		for (const FActualGpuMeshReadbackData* G : RawMeshes)
		{
			for (int32 v = 0; v < G->WorldPositions.Num(); ++v)
			{
				if (G->ValidSectionVertexMask.IsValidIndex(v) && !G->ValidSectionVertexMask[v]) continue;
				const FVector& P = G->WorldPositions[v];
				if (!FMath::IsFinite(P.X) || !FMath::IsFinite(P.Y) || !FMath::IsFinite(P.Z)) continue;
				CentroidAccum += P;
				++TotalValidV;
				const double Z = FVector::DotProduct(P, UpAxis);
				MinZ = FMath::Min(MinZ, Z);
				MaxZ = FMath::Max(MaxZ, Z);
			}
		}
		if (TotalValidV < 3 || MaxZ <= MinZ + 1.0)
		{
			Report.FailureCode = TEXT("BARE_SKIN_INVALID_TARGET");
			Report.FailureCodes.Add(Report.FailureCode);
			Report.SummaryLog = TEXT("[ADO BareSkinOptics] Degenerate mesh bounds.");
			return Report;
		}
		const FVector MeshCenter = CentroidAccum / static_cast<double>(TotalValidV);

		// When no skeleton landmarks existed, choose LeftAxis / FwdAxis from principal lateral vs anteroposterior extent
		if (!CharFrame.bDerivedFromSkeleton)
		{
			const FVector BaseTransformFwd = SkinComps[0]->GetComponentTransform().GetUnitAxis(EAxis::Y);
			const FVector BaseTransformLeft = SkinComps[0]->GetComponentTransform().GetUnitAxis(EAxis::X);
			FVector CandLeft = (BaseTransformLeft - UpAxis * FVector::DotProduct(BaseTransformLeft, UpAxis)).GetSafeNormal();
			if (CandLeft.IsNearlyZero())
			{
				CandLeft = FVector::CrossProduct(BaseTransformFwd, UpAxis).GetSafeNormal();
			}
			if (!CandLeft.IsNearlyZero())
			{
				// Pick wider horizontal axis as LeftAxis and shallower as FwdAxis for torso mannequins
				const FVector OrthoB = FVector::CrossProduct(UpAxis, CandLeft).GetSafeNormal();
				double MinA = 1e18, MaxA = -1e18, MinB = 1e18, MaxB = -1e18;
				for (const FActualGpuMeshReadbackData* G : RawMeshes)
				{
					for (int32 v = 0; v < G->WorldPositions.Num(); ++v)
					{
						if (G->ValidSectionVertexMask.IsValidIndex(v) && !G->ValidSectionVertexMask[v]) continue;
						const FVector& PosV = G->WorldPositions[v];
						if (!FMath::IsFinite(PosV.X) || !FMath::IsFinite(PosV.Y) || !FMath::IsFinite(PosV.Z)) continue;
						const FVector Rel = PosV - MeshCenter;
						const double A = FVector::DotProduct(Rel, CandLeft);
						const double B = FVector::DotProduct(Rel, OrthoB);
						MinA = FMath::Min(MinA, A); MaxA = FMath::Max(MaxA, A);
						MinB = FMath::Min(MinB, B); MaxB = FMath::Max(MaxB, B);
					}
				}
				if ((MaxB - MinB) > (MaxA - MinA) * 1.15)
				{
					LeftAxis = OrthoB;
					FwdAxis = -CandLeft;
				}
				else
				{
					LeftAxis = CandLeft;
					FwdAxis = OrthoB;
				}
			}
		}

		CharFrame.UpAxis = UpAxis;
		CharFrame.LeftAxis = LeftAxis;
		CharFrame.FwdAxis = FwdAxis;

		FAnatomicalBustRegion BustRegion;
		if (PrimarySkinned && RawMeshes.Num() > 0 && ValidGeomComps.Num() == RawMeshes.Num())
		{
			const FActualGpuMeshReadbackData* BodyGeomForBust = nullptr;
			const FActualGpuMeshReadbackData* FaceGeomForBust = nullptr;
			for (int32 vi = 0; vi < ValidGeomComps.Num(); ++vi)
			{
				if (ValidGeomComps[vi] == PrimarySkinned)
				{
					BodyGeomForBust = RawMeshes[vi];
				}
				else if (!FaceGeomForBust && IsValid(ValidGeomComps[vi]))
				{
					const FString Low = ValidGeomComps[vi]->GetName().ToLower();
					if (Low.Contains(TEXT("face")) || Low.Contains(TEXT("head")))
					{
						FaceGeomForBust = RawMeshes[vi];
					}
				}
			}
			if (!BodyGeomForBust)
			{
				BodyGeomForBust = RawMeshes[0];
			}
			if (BodyGeomForBust)
			{
				ResolveAnatomicalBustRegion(PrimarySkinned, *BodyGeomForBust, FaceGeomForBust, CharFrame, BustRegion);
			}
		}

		const double FullHeightCm = MaxZ - MinZ;
		// Smooth non-cliff fallback for non-skeleton / cropped static meshes
		const double FullBodyAlpha = FMath::SmoothStep(70.0, 125.0, FullHeightCm);
		const double FallbackPelvisZ = MinZ + FMath::Lerp(0.34, 0.52, FullBodyAlpha) * FullHeightCm;
		const double FallbackNeckZ = MinZ + FMath::Lerp(0.90, 0.84, FullBodyAlpha) * FullHeightCm;
		const double OriginUp = FVector::DotProduct(CharFrame.Origin, UpAxis);

		const double PelvisZ = LM.bHasPelvis
			? FVector::DotProduct(LM.PelvisLoc, UpAxis)
			: ((BustRegion.bValid && BustRegion.bDerivedFromSkeleton) ? (OriginUp + BustRegion.PelvisUp) : FallbackPelvisZ);
		const double NeckZ = (LM.bHasNeck || LM.bHasSpineTop)
			? FVector::DotProduct(LM.bHasNeck ? LM.NeckLoc : LM.SpineTopLoc, UpAxis)
			: ((BustRegion.bValid && BustRegion.bDerivedFromSkeleton) ? (OriginUp + BustRegion.ClavicleUp + 3.0) : FallbackNeckZ);

		const double TorsoLen = FMath::Max(14.0, NeckZ - PelvisZ);
		const double ThighLowZ = FMath::Max(MinZ, PelvisZ - 0.82 * TorsoLen);
		const double BriefLegZ = PelvisZ - 0.22 * TorsoLen;
		const double WaistbandZ = PelvisZ + 0.16 * TorsoLen;
		const double UnderbustZ = (BustRegion.bValid && BustRegion.bDerivedFromSkeleton)
			? (OriginUp + BustRegion.UnderbustUp)
			: (PelvisZ + 0.46 * TorsoLen);
		const double ChestHighZ = FMath::Min(MaxZ, NeckZ + 0.04 * TorsoLen);

		// Measure trunk half-width around waist/pelvis [BriefLegZ .. UnderbustZ] to exclude lowered arms/hands
		TArray<double> AbsLatSamples;
		for (const FActualGpuMeshReadbackData* G : RawMeshes)
		{
			for (int32 v = 0; v < G->WorldPositions.Num(); ++v)
			{
				if (G->ValidSectionVertexMask.IsValidIndex(v) && !G->ValidSectionVertexMask[v]) continue;
				const FVector& P = G->WorldPositions[v];
				if (!FMath::IsFinite(P.X) || !FMath::IsFinite(P.Y) || !FMath::IsFinite(P.Z)) continue;
				const double Z = FVector::DotProduct(P, UpAxis);
				const double Lat = FVector::DotProduct(P - MeshCenter, LeftAxis);
				const double Fwd = FVector::DotProduct(P - MeshCenter, FwdAxis);
				MinLat = FMath::Min(MinLat, Lat); MaxLat = FMath::Max(MaxLat, Lat);
				MinFwd = FMath::Min(MinFwd, Fwd); MaxFwd = FMath::Max(MaxFwd, Fwd);
				if (Z >= PelvisZ - 0.10 * TorsoLen && Z <= WaistbandZ + 0.15 * TorsoLen)
				{
					AbsLatSamples.Add(FMath::Abs(Lat));
				}
			}
		}
		AbsLatSamples.Sort();
		const double TrunkHalfWidthCm = (AbsLatSamples.Num() >= 8)
			? FMath::Max(8.0, AbsLatSamples[FMath::Clamp(FMath::FloorToInt(AbsLatSamples.Num() * 0.72), 0, AbsLatSamples.Num() - 1)])
			: FMath::Max(8.0, 0.35 * (MaxLat - MinLat));
		const double TrunkMidFwd = 0.5 * (MinFwd + MaxFwd);
		const double TrunkDepthCm = FMath::Max(8.0, MaxFwd - MinFwd);

		auto ClassifyZone = [&](const FVector& WorldP, bool bFrontView) -> int32
		{
			const double Z = FVector::DotProduct(WorldP, UpAxis);
			const double Lat = FVector::DotProduct(WorldP - MeshCenter, LeftAxis);
			if (Z < ThighLowZ || Z > ChestHighZ) return INDEX_NONE;
			const double MaxAllowedLat = (Z >= UnderbustZ) ? (TrunkHalfWidthCm * 1.48) : (TrunkHalfWidthCm * 1.25);
			if (FMath::Abs(Lat) > MaxAllowedLat) return INDEX_NONE;

			if (Z >= BriefLegZ && Z <= WaistbandZ)
			{
				return static_cast<int32>(ESkinZone::PelvisGroinGlutes);
			}
			if (Z < BriefLegZ)
			{
				return static_cast<int32>(ESkinZone::UpperThighs);
			}
			if (!bFrontView)
			{
				return static_cast<int32>(ESkinZone::MidBack);
			}
			if (Z < UnderbustZ + 0.10 * TorsoLen)
			{
				return static_cast<int32>(ESkinZone::UnderbustMidriff);
			}
			return static_cast<int32>(ESkinZone::UpperChestShoulders);
		};

		// Ortho camera framing covering [ThighLowZ .. ChestHighZ] across trunk width
		const double RoiMidZ = 0.5 * (ThighLowZ + ChestHighZ);
		const FVector RoiCenter = MeshCenter + UpAxis * (RoiMidZ - FVector::DotProduct(MeshCenter, UpAxis));
		const float OrthoWidth = static_cast<float>(FMath::Max3(ChestHighZ - ThighLowZ, TrunkHalfWidthCm * 2.9, 24.0) * 1.10);
		const double CamStandOffCm = FMath::Max(TrunkDepthCm * 2.5, 80.0);

		const FVector FrontCamLoc = RoiCenter + FwdAxis * CamStandOffCm;
		const FRotator FrontCamRot = FRotationMatrix::MakeFromXZ(-FwdAxis, UpAxis).Rotator();
		const FVector BackCamLoc = RoiCenter - FwdAxis * CamStandOffCm;
		const FRotator BackCamRot = FRotationMatrix::MakeFromXZ(FwdAxis, UpAxis).Rotator();

		FSkinOrthoGrid FrontGrid, BackGrid;
		auto InitGrid = [&](FSkinOrthoGrid& Grid, const FVector& CLoc, const FRotator& CRot)
		{
			Grid.Res = SafeRes;
			Grid.CamLoc = CLoc;
			const FRotationMatrix RMat(CRot);
			Grid.CamFwd = RMat.GetScaledAxis(EAxis::X);
			Grid.CamRight = RMat.GetScaledAxis(EAxis::Y);
			Grid.CamUp = RMat.GetScaledAxis(EAxis::Z);
			Grid.OrthoWidth = OrthoWidth;
			const int32 N = SafeRes * SafeRes;
			Grid.ValidMask.Init(0, N);
			Grid.DepthCm.Init(1.0e9f, N);
			Grid.WorldPos.Init(FVector::ZeroVector, N);
			Grid.BaseColor.Init(FLinearColor::Black, N);
			Grid.ShadingNormals.Init(FVector::ZeroVector, N);
			Grid.SmoothGeoNormals.Init(FVector::ZeroVector, N);
			Grid.Roughness.Init(-1.0f, N);
			Grid.ZoneId.Init(255, N);
		};
		InitGrid(FrontGrid, FrontCamLoc, FrontCamRot);
		InitGrid(BackGrid, BackCamLoc, BackCamRot);

		Report.bUsedHardwareRhi = Session.HasHardwareRhi();

		// Always software-rasterize smooth 3D geometric normals so we know exact underlying mesh curvature per pixel
		FAovFrame SoftSmoothFront, SoftSmoothBack;
		FCaptureSession::SoftwareRasterizeAovFrame(SmoothGeoPtrs, FrontCamLoc, FrontCamRot, true, OrthoWidth, SafeRes, SoftSmoothFront);
		FCaptureSession::SoftwareRasterizeAovFrame(SmoothGeoPtrs, BackCamLoc, BackCamRot, true, OrthoWidth, SafeRes, SoftSmoothBack);

		bool bPopulatedFromGpu = false;
		if (Session.HasHardwareRhi())
		{
			Session.WarmupVirtualTextures(ValidGeomComps, FrontCamLoc, FrontCamRot, true, OrthoWidth, 2);
			FAovFrame GpuFront, GpuBack;
			const bool bOkF = Session.CaptureAovFrame(ValidGeomComps, FrontCamLoc, FrontCamRot, true, OrthoWidth, /*bCaptureBaseColor=*/true, /*bCaptureHdrColor=*/false, GpuFront);
			const bool bOkB = Session.CaptureAovFrame(ValidGeomComps, BackCamLoc, BackCamRot, true, OrthoWidth, /*bCaptureBaseColor=*/true, /*bCaptureHdrColor=*/false, GpuBack);
			TArray<FLinearColor> RoughFront, RoughBack;
			const bool bRoughF = Session.CaptureBufferVisualizationPass(ValidGeomComps, FrontCamLoc, FrontCamRot, true, OrthoWidth, FName(TEXT("Roughness")), RoughFront);
			const bool bRoughB = Session.CaptureBufferVisualizationPass(ValidGeomComps, BackCamLoc, BackCamRot, true, OrthoWidth, FName(TEXT("Roughness")), RoughBack);

			if (bOkF && bOkB && GpuFront.BaseColorPixels.Num() == SafeRes * SafeRes && GpuBack.BaseColorPixels.Num() == SafeRes * SafeRes)
			{
				auto PopulateGridFromAov = [&](FSkinOrthoGrid& Grid, const FAovFrame& GpuAov, const FAovFrame& SmoothGeoAov, const TArray<FLinearColor>& RoughBuf, bool bHasRough, bool bIsFront)
				{
					const double HalfOrtho = 0.5 * static_cast<double>(OrthoWidth);
					for (int32 y = 0; y < SafeRes; ++y)
					{
						const double V = 1.0 - (2.0 * (static_cast<double>(y) + 0.5) / static_cast<double>(SafeRes));
						for (int32 x = 0; x < SafeRes; ++x)
						{
							const int32 pi = y * SafeRes + x;
							const float D = GpuAov.DepthPixels[pi].R;
							if (!FMath::IsFinite(D) || D <= 0.05f || D >= 45000.0f) continue;
							const double U = (2.0 * (static_cast<double>(x) + 0.5) / static_cast<double>(SafeRes)) - 1.0;
							const FVector WP = Grid.CamLoc + Grid.CamRight * (U * HalfOrtho) + Grid.CamUp * (V * HalfOrtho) + Grid.CamFwd * static_cast<double>(D);
							const int32 ZId = ClassifyZone(WP, bIsFront);
							if (ZId == INDEX_NONE) continue;

							Grid.ValidMask[pi] = 1;
							Grid.DepthCm[pi] = D;
							Grid.WorldPos[pi] = WP;
							Grid.BaseColor[pi] = GpuAov.BaseColorPixels[pi];
							const FLinearColor& NPx = GpuAov.NormalPixels[pi];
							Grid.ShadingNormals[pi] = FVector(NPx.R, NPx.G, NPx.B).GetSafeNormal();
							if (SmoothGeoAov.NormalPixels.IsValidIndex(pi) && SmoothGeoAov.DepthPixels[pi].R > 0.05f && SmoothGeoAov.DepthPixels[pi].R < 45000.0f)
							{
								const FLinearColor& SN = SmoothGeoAov.NormalPixels[pi];
								Grid.SmoothGeoNormals[pi] = FVector(SN.R, SN.G, SN.B).GetSafeNormal();
							}
							else
							{
								Grid.SmoothGeoNormals[pi] = Grid.ShadingNormals[pi];
							}
							if (bHasRough && RoughBuf.IsValidIndex(pi) && FMath::IsFinite(RoughBuf[pi].R))
							{
								Grid.Roughness[pi] = FMath::Clamp(RoughBuf[pi].R, 0.0f, 1.0f);
							}
							Grid.ZoneId[pi] = static_cast<uint8>(ZId);
						}
					}
				};
				PopulateGridFromAov(FrontGrid, GpuFront, SoftSmoothFront, RoughFront, bRoughF, true);
				PopulateGridFromAov(BackGrid, GpuBack, SoftSmoothBack, RoughBack, bRoughB, false);
				bPopulatedFromGpu = true;
			}
		}

#if WITH_EDITOR
		// Deterministic -NullRHI / software UV0 + UTexture2D::Source rasterizer
		if (!bPopulatedFromGpu)
		{
			TMap<UTexture2D*, int32> TexCache;
			TArray<FDecodedCpuTexture> DecodedPool;
			TArray<TArray<FSlotMaterialTextures>> CompSlotMats;
			CompSlotMats.SetNum(ValidGeomComps.Num());

			for (int32 c = 0; c < ValidGeomComps.Num(); ++c)
			{
				UPrimitiveComponent* Comp = ValidGeomComps[c];
				const int32 NumSlots = FMath::Max(1, Comp->GetNumMaterials());
				CompSlotMats[c].SetNum(NumSlots);
				for (int32 s = 0; s < NumSlots; ++s)
				{
					ExtractSlotTexturesForMaterial(Comp->GetMaterial(s), TexCache, DecodedPool, CompSlotMats[c][s]);
				}
			}

			auto SoftwareRasterizeTexturedGrid = [&](FSkinOrthoGrid& Grid, bool bIsFront)
			{
				const double HalfOrtho = 0.5 * static_cast<double>(OrthoWidth);
				for (int32 c = 0; c < RawMeshes.Num(); ++c)
				{
					const FActualGpuMeshReadbackData& G = *RawMeshes[c];
					const FActualGpuMeshReadbackData& SG = SmoothGeoStorage[c];
					UPrimitiveComponent* Comp = ValidGeomComps[c];
					const int32 NumV = G.WorldPositions.Num();
					const int32 NumTris = G.Indices.Num() / 3;

					// Map triangle -> material slot when SkeletalMesh render data is available
					TArray<int32> TriSlot;
					TriSlot.Init(0, NumTris);
					if (const USkinnedMeshComponent* Sk = Cast<USkinnedMeshComponent>(Comp))
					{
						if (const FSkeletalMeshRenderData* RD = Sk->GetSkeletalMeshRenderData())
						{
							if (RD->LODRenderData.IsValidIndex(G.ActiveLOD))
							{
								for (const FSkelMeshRenderSection& Sec : RD->LODRenderData[G.ActiveLOD].RenderSections)
								{
									if (Sec.bDisabled) continue;
									const int32 StartT = static_cast<int32>(Sec.BaseIndex / 3);
									const int32 EndT = FMath::Min(NumTris, StartT + static_cast<int32>(Sec.NumTriangles));
									for (int32 t = StartT; t < EndT; ++t)
									{
										TriSlot[t] = FMath::Clamp<int32>(Sec.MaterialIndex, 0, CompSlotMats[c].Num() - 1);
									}
								}
							}
						}
					}

					for (int32 t = 0; t < NumTris; ++t)
					{
						const uint32 I0 = G.Indices[t * 3 + 0];
						const uint32 I1 = G.Indices[t * 3 + 1];
						const uint32 I2 = G.Indices[t * 3 + 2];
						if (I0 >= static_cast<uint32>(NumV) || I1 >= static_cast<uint32>(NumV) || I2 >= static_cast<uint32>(NumV)) continue;
						if (G.ValidSectionVertexMask.IsValidIndex(I0) &&
							(!G.ValidSectionVertexMask[I0] || !G.ValidSectionVertexMask[I1] || !G.ValidSectionVertexMask[I2]))
						{
							continue;
						}

						const FVector& P0 = G.WorldPositions[I0];
						const FVector& P1 = G.WorldPositions[I1];
						const FVector& P2 = G.WorldPositions[I2];

						auto ProjectToGrid = [&](const FVector& WP) -> FVector
						{
							const FVector Rel = WP - Grid.CamLoc;
							const double U = FVector::DotProduct(Rel, Grid.CamRight) / HalfOrtho;
							const double V = FVector::DotProduct(Rel, Grid.CamUp) / HalfOrtho;
							const double D = FVector::DotProduct(Rel, Grid.CamFwd);
							return FVector(
								0.5 * (U + 1.0) * static_cast<double>(SafeRes),
								0.5 * (1.0 - V) * static_cast<double>(SafeRes),
								D);
						};

						const FVector S0 = ProjectToGrid(P0);
						const FVector S1 = ProjectToGrid(P1);
						const FVector S2 = ProjectToGrid(P2);
						if (S0.Z <= 0.05 && S1.Z <= 0.05 && S2.Z <= 0.05) continue;

						// Back-face cull triangles pointing away from camera on single-sided skin
						const FVector AvgGeoN = (SG.WorldNormals[I0] + SG.WorldNormals[I1] + SG.WorldNormals[I2]).GetSafeNormal();
						if (FVector::DotProduct(AvgGeoN, -Grid.CamFwd) < -0.05) continue;

						const int32 MinPX = FMath::Clamp(FMath::FloorToInt(FMath::Min3(S0.X, S1.X, S2.X)), 0, SafeRes - 1);
						const int32 MaxPX = FMath::Clamp(FMath::CeilToInt(FMath::Max3(S0.X, S1.X, S2.X)), 0, SafeRes - 1);
						const int32 MinPY = FMath::Clamp(FMath::FloorToInt(FMath::Min3(S0.Y, S1.Y, S2.Y)), 0, SafeRes - 1);
						const int32 MaxPY = FMath::Clamp(FMath::CeilToInt(FMath::Max3(S0.Y, S1.Y, S2.Y)), 0, SafeRes - 1);
						const double Area2 = (S1.X - S0.X) * (S2.Y - S0.Y) - (S2.X - S0.X) * (S1.Y - S0.Y);
						if (FMath::Abs(Area2) < 1.0e-6) continue;
						const double InvArea2 = 1.0 / Area2;

						FVector2f UV0(0.0f, 0.0f), UV1(0.0f, 0.0f), UV2(0.0f, 0.0f);
						bool bHasUV = false;
						if (G.bVerticesInRenderOrder && G.UVs0.Num() == NumV)
						{
							UV0 = G.UVs0[I0]; UV1 = G.UVs0[I1]; UV2 = G.UVs0[I2];
							bHasUV = true;
						}
						else if (G.CornerUVs0.Num() == G.Indices.Num())
						{
							UV0 = G.CornerUVs0[t * 3 + 0];
							UV1 = G.CornerUVs0[t * 3 + 1];
							UV2 = G.CornerUVs0[t * 3 + 2];
							bHasUV = true;
						}

						// Build triangle tangent basis from dP / dUV when UV exists
						FVector TriTan = G.WorldTangents.IsValidIndex(I0) ? G.WorldTangents[I0].GetSafeNormal() : FVector::ZeroVector;
						float BinormSign = G.WorldBinormalSigns.IsValidIndex(I0) ? G.WorldBinormalSigns[I0] : 1.0f;
						if (bHasUV && TriTan.IsNearlyZero())
						{
							const FVector DP1 = P1 - P0;
							const FVector DP2 = P2 - P0;
							const FVector2f DUV1 = UV1 - UV0;
							const FVector2f DUV2 = UV2 - UV0;
							const double Det = static_cast<double>(DUV1.X) * DUV2.Y - static_cast<double>(DUV1.Y) * DUV2.X;
							if (FMath::Abs(Det) > 1.0e-8)
							{
								TriTan = ((DP1 * DUV2.Y - DP2 * DUV1.Y) / Det).GetSafeNormal();
								BinormSign = (Det < 0.0) ? -1.0f : 1.0f;
							}
						}
						if (TriTan.IsNearlyZero())
						{
							TriTan = FVector::CrossProduct(UpAxis, AvgGeoN).GetSafeNormal();
							if (TriTan.IsNearlyZero()) TriTan = LeftAxis;
						}

						const FSlotMaterialTextures& SlotMat = CompSlotMats[c][TriSlot[t]];

						for (int32 py = MinPY; py <= MaxPY; ++py)
						{
							const double SampleY = static_cast<double>(py) + 0.5;
							for (int32 px = MinPX; px <= MaxPX; ++px)
							{
								const double SampleX = static_cast<double>(px) + 0.5;
								const double W0 = ((S1.X - SampleX) * (S2.Y - SampleY) - (S2.X - SampleX) * (S1.Y - SampleY)) * InvArea2;
								const double W1 = ((S2.X - SampleX) * (S0.Y - SampleY) - (S0.X - SampleX) * (S2.Y - SampleY)) * InvArea2;
								const double W2 = 1.0 - W0 - W1;
								if (W0 < -1.0e-4 || W1 < -1.0e-4 || W2 < -1.0e-4) continue;

								const float D = static_cast<float>(W0 * S0.Z + W1 * S1.Z + W2 * S2.Z);
								const int32 pi = py * SafeRes + px;
								if (D <= 0.05f || D >= Grid.DepthCm[pi]) continue;

								const FVector WP = P0 * W0 + P1 * W1 + P2 * W2;
								const int32 ZId = ClassifyZone(WP, bIsFront);
								if (ZId == INDEX_NONE) continue;

								const FVector SmoothN = (SG.WorldNormals[I0] * W0 + SG.WorldNormals[I1] * W1 + SG.WorldNormals[I2] * W2).GetSafeNormal();
								FVector ShadeN = (G.WorldNormals.IsValidIndex(I0) && G.WorldNormals.IsValidIndex(I1) && G.WorldNormals.IsValidIndex(I2))
									? (G.WorldNormals[I0] * W0 + G.WorldNormals[I1] * W1 + G.WorldNormals[I2] * W2).GetSafeNormal()
									: SmoothN;
								FLinearColor Albedo = SlotMat.ConstantAlbedo;
								float Rough = SlotMat.ConstantRoughness;

								if (bHasUV)
								{
									const FVector2f UV = UV0 * static_cast<float>(W0) + UV1 * static_cast<float>(W1) + UV2 * static_cast<float>(W2);
									if (SlotMat.AlbedoTexIdx != INDEX_NONE)
									{
										DecodedPool[SlotMat.AlbedoTexIdx].SampleUv(UV, Albedo);
									}
									if (SlotMat.RoughnessTexIdx != INDEX_NONE)
									{
										FLinearColor RoughSample;
										if (DecodedPool[SlotMat.RoughnessTexIdx].SampleUv(UV, RoughSample))
										{
											Rough = FMath::Clamp((SlotMat.RoughnessChannel == 1) ? RoughSample.G : RoughSample.R, 0.0f, 1.0f);
										}
									}
									if (SlotMat.NormalTexIdx != INDEX_NONE)
									{
										FLinearColor NormSample;
										if (DecodedPool[SlotMat.NormalTexIdx].SampleUv(UV, NormSample))
										{
											// UE5 tangent-space normal map decoding ([0..1] -> [-1..1])
											const double TanX = static_cast<double>(NormSample.R) * 2.0 - 1.0;
											const double TanY = static_cast<double>(NormSample.G) * 2.0 - 1.0;
											const double TanZ = FMath::Max(0.05, static_cast<double>(NormSample.B) * 2.0 - 1.0);
											const FVector T = (TriTan - ShadeN * FVector::DotProduct(TriTan, ShadeN)).GetSafeNormal();
											const FVector B = FVector::CrossProduct(ShadeN, T).GetSafeNormal() * static_cast<double>(BinormSign);
											const FVector Mapped = (T * TanX + B * TanY + ShadeN * TanZ).GetSafeNormal();
											if (!Mapped.IsNearlyZero())
											{
												ShadeN = Mapped;
											}
										}
									}
								}

								Grid.ValidMask[pi] = 1;
								Grid.DepthCm[pi] = D;
								Grid.WorldPos[pi] = WP;
								Grid.BaseColor[pi] = Albedo;
								Grid.ShadingNormals[pi] = ShadeN;
								Grid.SmoothGeoNormals[pi] = SmoothN;
								Grid.Roughness[pi] = Rough;
								Grid.ZoneId[pi] = static_cast<uint8>(ZId);
							}
						}
					}
				}
			};

			SoftwareRasterizeTexturedGrid(FrontGrid, true);
			SoftwareRasterizeTexturedGrid(BackGrid, false);
		}
#endif // WITH_EDITOR

		// Accumulate 5-zone color, chroma, roughness, and micro-normal metrics
		struct FZoneAccum
		{
			int32 Count = 0;
			FLinearColor ColorSum = FLinearColor(0, 0, 0, 0);
			double LumSum = 0.0;
			double ChromaSum = 0.0;
			double RoughSum = 0.0;
			int32 RoughCount = 0;
			double MicroNormSum = 0.0;
			int32 MicroNormCount = 0;
		};
		FZoneAccum Zones[static_cast<int32>(ESkinZone::Count)];

		auto AccumulateGridZones = [&](const FSkinOrthoGrid& Grid)
		{
			for (int32 y = 0; y < SafeRes; ++y)
			{
				for (int32 x = 0; x < SafeRes; ++x)
				{
					const int32 pi = y * SafeRes + x;
					if (!Grid.ValidMask[pi] || Grid.ZoneId[pi] >= static_cast<uint8>(ESkinZone::Count)) continue;
					FZoneAccum& ZA = Zones[Grid.ZoneId[pi]];
					const FLinearColor& C = Grid.BaseColor[pi];
					ZA.Count++;
					ZA.ColorSum += C;
					ZA.LumSum += LinearLuminance(C);
					ZA.ChromaSum += ComputeHsvChroma(C);
					if (Grid.Roughness[pi] >= 0.0f)
					{
						ZA.RoughSum += Grid.Roughness[pi];
						ZA.RoughCount++;
					}
					if (x + 1 < SafeRes && Grid.ValidMask[pi + 1] && FMath::Abs(Grid.DepthCm[pi + 1] - Grid.DepthCm[pi]) <= 1.2f)
					{
						const float GeoStep = AngleBetweenNormalsDeg(Grid.SmoothGeoNormals[pi], Grid.SmoothGeoNormals[pi + 1]);
						const float ShadeStep = AngleBetweenNormalsDeg(Grid.ShadingNormals[pi], Grid.ShadingNormals[pi + 1]);
						ZA.MicroNormSum += FMath::Max(0.0f, ShadeStep - GeoStep);
						ZA.MicroNormCount++;
					}
				}
			}
		};
		AccumulateGridZones(FrontGrid);
		AccumulateGridZones(BackGrid);

		Report.ZoneMetrics.Reserve(static_cast<int32>(ESkinZone::Count));
		for (int32 z = 0; z < static_cast<int32>(ESkinZone::Count); ++z)
		{
			const FZoneAccum& ZA = Zones[z];
			FBareSkinZoneMetric ZM;
			ZM.ZoneName = GetSkinZoneName(static_cast<ESkinZone>(z));
			ZM.SampleCount = ZA.Count;
			if (ZA.Count > 0)
			{
				ZM.MeanLinearLuminance = static_cast<float>(ZA.LumSum / static_cast<double>(ZA.Count));
				ZM.MeanHsvChroma = static_cast<float>(ZA.ChromaSum / static_cast<double>(ZA.Count));
			}
			if (ZA.RoughCount > 0)
			{
				ZM.MeanRoughness = static_cast<float>(ZA.RoughSum / static_cast<double>(ZA.RoughCount));
			}
			if (ZA.MicroNormCount > 0)
			{
				ZM.MicroNormalRoughnessDeg = static_cast<float>(ZA.MicroNormSum / static_cast<double>(ZA.MicroNormCount));
			}
			Report.ZoneMetrics.Add(MoveTemp(ZM));
		}

		// Reference bare skin chroma & linear RGB from UpperChestShoulders + UpperThighs + UnderbustMidriff
		double RefChromaWeighted = 0.0;
		int32 RefChromaWeight = 0;
		FLinearColor RefRgbAccum(0, 0, 0, 0);
		int32 RefRgbCount = 0;
		const int32 RefZoneIndices[3] = {
			static_cast<int32>(ESkinZone::UpperChestShoulders),
			static_cast<int32>(ESkinZone::UpperThighs),
			static_cast<int32>(ESkinZone::UnderbustMidriff)
		};
		for (int32 idx = 0; idx < 3; ++idx)
		{
			const FZoneAccum& RZA = Zones[RefZoneIndices[idx]];
			if (RZA.Count >= 12)
			{
				// Weight Chest & Thighs primary (full weight) and Midriff secondary
				const int32 W = (idx < 2) ? RZA.Count : (RZA.Count / 2);
				RefChromaWeighted += (RZA.ChromaSum / static_cast<double>(RZA.Count)) * static_cast<double>(W);
				RefChromaWeight += W;
				RefRgbAccum += RZA.ColorSum;
				RefRgbCount += RZA.Count;
			}
		}

		const FZoneAccum& PelvisZA = Zones[static_cast<int32>(ESkinZone::PelvisGroinGlutes)];
		if (RefChromaWeight > 0)
		{
			Report.ReferenceSkinChroma = static_cast<float>(RefChromaWeighted / static_cast<double>(RefChromaWeight));
		}
		if (PelvisZA.Count >= 12)
		{
			Report.PelvisZoneChroma = static_cast<float>(PelvisZA.ChromaSum / static_cast<double>(PelvisZA.Count));
		}
		if (Report.ReferenceSkinChroma >= 0.12f && PelvisZA.Count >= 12)
		{
			Report.PelvisToSkinChromaRatio = Report.PelvisZoneChroma / Report.ReferenceSkinChroma;
		}
		else
		{
			Report.PelvisToSkinChromaRatio = 1.0f;
		}

		if (RefRgbCount >= 12 && PelvisZA.Count >= 12)
		{
			const FLinearColor MeanRef = RefRgbAccum / static_cast<float>(RefRgbCount);
			const FLinearColor MeanPelvis = PelvisZA.ColorSum / static_cast<float>(PelvisZA.Count);
			const float DR = MeanPelvis.R - MeanRef.R;
			const float DG = MeanPelvis.G - MeanRef.G;
			const float DB = MeanPelvis.B - MeanRef.B;
			Report.PelvisToSkinAlbedoDelta = FMath::Sqrt(DR * DR + DG * DG + DB * DB);
		}

		// Smooth-geometry Garment Horizon Ridge Scan (Waistband, UnderbustBra, BriefLegHem)
		struct FHorizonSpec
		{
			const TCHAR* Name;
			double HorizonZ;
		};
		const FHorizonSpec Horizons[3] = {
			{ TEXT("Waistband"),    WaistbandZ },
			{ TEXT("UnderbustBra"), UnderbustZ },
			{ TEXT("BriefLegHem"),  BriefLegZ }
		};
		const double HorizonHalfBandCm = FMath::Max(2.2, 0.09 * TorsoLen);

		auto EvaluateHorizonsOnGrid = [&](const FSkinOrthoGrid& Grid, const TCHAR* ViewPrefix)
		{
			for (const FHorizonSpec& H : Horizons)
			{
				TArray<float> ColMaxNormSteps;
				TArray<float> ColMaxRoughSteps;
				for (int32 x = 2; x < SafeRes - 2; ++x)
				{
					float BestNormInCol = -1.0f;
					float BestRoughInCol = -1.0f;
					for (int32 y = 1; y < SafeRes - 2; ++y)
					{
						const int32 p0 = y * SafeRes + x;
						const int32 p1 = (y + 1) * SafeRes + x;
						const int32 p2 = (y + 2) * SafeRes + x;
						if (!Grid.ValidMask[p0] || !Grid.ValidMask[p2]) continue;
						const double Z0 = FVector::DotProduct(Grid.WorldPos[p0], UpAxis);
						if (FMath::Abs(Z0 - H.HorizonZ) > HorizonHalfBandCm) continue;
						if (FMath::Abs(Grid.DepthCm[p2] - Grid.DepthCm[p0]) > 1.2f) continue;

						// Crucial invariant: only inspect horizons where underlying 3D mesh geometry is smooth (<= 10 deg)!
						const float GeoStep = AngleBetweenNormalsDeg(Grid.SmoothGeoNormals[p0], Grid.SmoothGeoNormals[p2]);
						if (GeoStep > 10.0f) continue;

						const float ShadeStep1 = Grid.ValidMask[p1]
							? FMath::Max(0.0f, AngleBetweenNormalsDeg(Grid.ShadingNormals[p0], Grid.ShadingNormals[p1]) -
								AngleBetweenNormalsDeg(Grid.SmoothGeoNormals[p0], Grid.SmoothGeoNormals[p1]))
							: 0.0f;
						const float ShadeStep2 = FMath::Max(0.0f, AngleBetweenNormalsDeg(Grid.ShadingNormals[p0], Grid.ShadingNormals[p2]) - GeoStep);
						BestNormInCol = FMath::Max3(BestNormInCol, ShadeStep1, ShadeStep2);

						if (Grid.Roughness[p0] >= 0.0f && Grid.Roughness[p2] >= 0.0f)
						{
							const float RStep2 = FMath::Abs(Grid.Roughness[p2] - Grid.Roughness[p0]);
							const float RStep1 = (Grid.ValidMask[p1] && Grid.Roughness[p1] >= 0.0f)
								? FMath::Abs(Grid.Roughness[p1] - Grid.Roughness[p0])
								: 0.0f;
							BestRoughInCol = FMath::Max3(BestRoughInCol, RStep1, RStep2);
						}
					}
					if (BestNormInCol >= 0.0f) ColMaxNormSteps.Add(BestNormInCol);
					if (BestRoughInCol >= 0.0f) ColMaxRoughSteps.Add(BestRoughInCol);
				}

				// Require >= 6 valid lateral columns so isolated freckles/navels don't masquerade as a full garment band
				if (ColMaxNormSteps.Num() >= 6)
				{
					ColMaxNormSteps.Sort();
					const float P85Norm = ColMaxNormSteps[FMath::Clamp(FMath::FloorToInt(ColMaxNormSteps.Num() * 0.85f), 0, ColMaxNormSteps.Num() - 1)];
					if (P85Norm > Report.MaxGarmentHorizonNormalStepDeg)
					{
						Report.MaxGarmentHorizonNormalStepDeg = P85Norm;
						Report.WorstGarmentImpressionHorizon = FString::Printf(TEXT("%s_%s"), ViewPrefix, H.Name);
					}
				}
				if (ColMaxRoughSteps.Num() >= 6)
				{
					ColMaxRoughSteps.Sort();
					const float P85Rough = ColMaxRoughSteps[FMath::Clamp(FMath::FloorToInt(ColMaxRoughSteps.Num() * 0.85f), 0, ColMaxRoughSteps.Num() - 1)];
					if (P85Rough > Report.MaxGarmentHorizonRoughnessStep)
					{
						Report.MaxGarmentHorizonRoughnessStep = P85Rough;
						if (Report.WorstGarmentImpressionHorizon.IsEmpty() || P85Rough > Config.MaxAllowedGarmentHorizonRoughnessStep)
						{
							Report.WorstGarmentImpressionHorizon = FString::Printf(TEXT("%s_%s"), ViewPrefix, H.Name);
						}
					}
				}
			}
		};
		EvaluateHorizonsOnGrid(FrontGrid, TEXT("Front"));
		EvaluateHorizonsOnGrid(BackGrid, TEXT("Back"));

		// 8x8 Sub-Zone Micro-Normal Stucco Hotspot Scan
		TArray<float> PatchRoughnesses;
		float WorstStucco = 0.0f;
		FString WorstStuccoLabel;
		auto EvaluateSubPatches = [&](const FSkinOrthoGrid& Grid, const TCHAR* ViewPrefix)
		{
			constexpr int32 GridDim = 8;
			const int32 CellPx = FMath::Max(4, SafeRes / GridDim);
			for (int32 cy = 0; cy < GridDim; ++cy)
			{
				for (int32 cx = 0; cx < GridDim; ++cx)
				{
					const int32 X0 = cx * CellPx;
					const int32 X1 = (cx == GridDim - 1) ? (SafeRes - 1) : FMath::Min(SafeRes - 1, X0 + CellPx);
					const int32 Y0 = cy * CellPx;
					const int32 Y1 = (cy == GridDim - 1) ? (SafeRes - 1) : FMath::Min(SafeRes - 1, Y0 + CellPx);
					double StepSum = 0.0;
					int32 StepCount = 0;
					int32 ZoneVotes[static_cast<int32>(ESkinZone::Count)] = { 0 };

					for (int32 y = Y0; y < Y1; ++y)
					{
						for (int32 x = X0; x < X1; ++x)
						{
							const int32 pi = y * SafeRes + x;
							if (!Grid.ValidMask[pi]) continue;
							if (Grid.ZoneId[pi] < static_cast<uint8>(ESkinZone::Count))
							{
								ZoneVotes[Grid.ZoneId[pi]]++;
							}
							if (Grid.ValidMask[pi + 1] && FMath::Abs(Grid.DepthCm[pi + 1] - Grid.DepthCm[pi]) <= 1.0f)
							{
								const float GeoS = AngleBetweenNormalsDeg(Grid.SmoothGeoNormals[pi], Grid.SmoothGeoNormals[pi + 1]);
								const float ShaS = AngleBetweenNormalsDeg(Grid.ShadingNormals[pi], Grid.ShadingNormals[pi + 1]);
								StepSum += FMath::Max(0.0f, ShaS - GeoS);
								++StepCount;
							}
							const int32 pDown = (y + 1) * SafeRes + x;
							if (Grid.ValidMask[pDown] && FMath::Abs(Grid.DepthCm[pDown] - Grid.DepthCm[pi]) <= 1.0f)
							{
								const float GeoS = AngleBetweenNormalsDeg(Grid.SmoothGeoNormals[pi], Grid.SmoothGeoNormals[pDown]);
								const float ShaS = AngleBetweenNormalsDeg(Grid.ShadingNormals[pi], Grid.ShadingNormals[pDown]);
								StepSum += FMath::Max(0.0f, ShaS - GeoS);
								++StepCount;
							}
						}
					}

					if (StepCount >= 20)
					{
						const float MeanDeg = static_cast<float>(StepSum / static_cast<double>(StepCount));
						PatchRoughnesses.Add(MeanDeg);
						if (MeanDeg > WorstStucco)
						{
							WorstStucco = MeanDeg;
							int32 BestZ = 0;
							for (int32 z = 1; z < static_cast<int32>(ESkinZone::Count); ++z)
							{
								if (ZoneVotes[z] > ZoneVotes[BestZ]) BestZ = z;
							}
							WorstStuccoLabel = FString::Printf(TEXT("%s_%s_Patch(%d,%d)"),
								ViewPrefix, GetSkinZoneName(static_cast<ESkinZone>(BestZ)), cx, cy);
						}
					}
				}
			}
		};
		EvaluateSubPatches(FrontGrid, TEXT("Front"));
		EvaluateSubPatches(BackGrid, TEXT("Back"));

		if (PatchRoughnesses.Num() > 0)
		{
			PatchRoughnesses.Sort();
			Report.MedianSubZoneNormalRoughnessDeg = PatchRoughnesses[PatchRoughnesses.Num() / 2];
			Report.MaxSubZoneNormalStuccoDeg = WorstStucco;
			Report.WorstStuccoSubZoneLabel = WorstStuccoLabel;
		}

		// Evaluate failure gates in severity order
		auto AddFailure = [&](const TCHAR* Code)
		{
			Report.FailureCodes.AddUnique(Code);
			if (Report.FailureCode == TEXT("NONE"))
			{
				Report.FailureCode = Code;
			}
		};

		if (bHasFallbackMat)
		{
			AddFailure(TEXT("WORLD_GRID_FALLBACK_MATERIAL"));
		}
		if (Report.ActiveUnderwearOrBodyHiderParams.Num() > 0)
		{
			AddFailure(TEXT("SKIN_ACTIVE_UNDERWEAR_MASK_OR_BODY_HIDER"));
		}
		if ((Report.ReferenceSkinChroma >= 0.12f && Report.PelvisToSkinChromaRatio < Config.MinAllowedPelvisToSkinChromaRatio) ||
			Report.PelvisToSkinAlbedoDelta > Config.MaxAllowedPelvisToSkinAlbedoDelta)
		{
			AddFailure(TEXT("SKIN_BAKED_GREY_UNDERWEAR_ALBEDO"));
		}
		if (Report.MaxGarmentHorizonNormalStepDeg > Config.MaxAllowedGarmentHorizonNormalStepDeg ||
			Report.MaxGarmentHorizonRoughnessStep > Config.MaxAllowedGarmentHorizonRoughnessStep)
		{
			AddFailure(TEXT("SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION"));
		}
		if (PatchRoughnesses.Num() >= 4 &&
			Report.MaxSubZoneNormalStuccoDeg > Config.MaxAllowedSubZoneNormalStuccoDeg &&
			Report.MaxSubZoneNormalStuccoDeg > FMath::Max(2.4f * Report.MedianSubZoneNormalRoughnessDeg, Report.MedianSubZoneNormalRoughnessDeg + 3.5f))
		{
			AddFailure(TEXT("SKIN_LOCALIZED_NORMAL_STUCCO_HOTSPOT"));
		}

		Report.bPassed = (Report.FailureCodes.Num() == 0);

		{
			if (bHasFallbackMat)
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("WORLD_GRID_FALLBACK_MATERIAL");
				Off.RegionName = TEXT("SkinMaterial");
				Off.LocationCm = RoiCenter;
				Off.SeverityMm = 100.0f;
				Off.Detail = TEXT("Skin component renders WorldGrid/fallback checkerboard material.");
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			for (const FString& Param : Report.ActiveUnderwearOrBodyHiderParams)
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("SKIN_ACTIVE_UNDERWEAR_MASK_OR_BODY_HIDER");
				Off.RegionName = TEXT("MaterialParam");
				Off.LocationCm = RoiCenter;
				Off.SeverityMm = 50.0f;
				Off.Detail = FString::Printf(TEXT("Active underwear/body-hider parameter: %s"), *Param);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			if (Report.FailureCodes.Contains(TEXT("SKIN_BAKED_GREY_UNDERWEAR_ALBEDO")))
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("SKIN_BAKED_GREY_UNDERWEAR_ALBEDO");
				Off.RegionName = TEXT("PelvisGroinGlutes");
				Off.LocationCm = MeshCenter + UpAxis * (PelvisZ - FVector::DotProduct(MeshCenter, UpAxis));
				Off.SeverityMm = FMath::Max((1.0f - Report.PelvisToSkinChromaRatio) * 100.0f, Report.PelvisToSkinAlbedoDelta * 100.0f);
				Off.SecondaryMetricMm = Report.PelvisToSkinAlbedoDelta;
				Off.Detail = FString::Printf(TEXT("Pelvis chroma ratio=%.2f (delta=%.3f vs bare skin)."), Report.PelvisToSkinChromaRatio, Report.PelvisToSkinAlbedoDelta);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			if (Report.FailureCodes.Contains(TEXT("SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION")))
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("SKIN_BAKED_GARMENT_NORMAL_OR_ROUGHNESS_IMPRESSION");
				Off.RegionName = Report.WorstGarmentImpressionHorizon.IsEmpty() ? TEXT("GarmentHorizon") : Report.WorstGarmentImpressionHorizon;
				Off.LocationCm = RoiCenter;
				Off.SeverityMm = FMath::Max(Report.MaxGarmentHorizonNormalStepDeg, Report.MaxGarmentHorizonRoughnessStep * 100.0f);
				Off.SecondaryMetricMm = Report.MaxGarmentHorizonRoughnessStep;
				Off.Detail = FString::Printf(TEXT("Baked garment seam on %s: normStep=%.1f deg, roughStep=%.2f."),
					*Off.RegionName, Report.MaxGarmentHorizonNormalStepDeg, Report.MaxGarmentHorizonRoughnessStep);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			if (Report.FailureCodes.Contains(TEXT("SKIN_LOCALIZED_NORMAL_STUCCO_HOTSPOT")))
			{
				FOpticsVertexOffender Off;
				Off.IssueType = TEXT("SKIN_LOCALIZED_NORMAL_STUCCO_HOTSPOT");
				Off.RegionName = Report.WorstStuccoSubZoneLabel.IsEmpty() ? TEXT("SubPatch") : Report.WorstStuccoSubZoneLabel;
				Off.LocationCm = RoiCenter;
				Off.SeverityMm = Report.MaxSubZoneNormalStuccoDeg;
				Off.SecondaryMetricMm = Report.MedianSubZoneNormalRoughnessDeg;
				Off.Detail = FString::Printf(TEXT("Localized normal stucco hotspot %.1f deg (median %.1f deg) at %s."),
					Report.MaxSubZoneNormalStuccoDeg, Report.MedianSubZoneNormalRoughnessDeg, *Off.RegionName);
				Report.TopOffenders.Add(MoveTemp(Off));
			}
			FinalizeTopOpticsOffenders(Report.TopOffenders, 16);
			const FOpticsJsonMetric Metrics[] = {
				FOpticsJsonMetric::Str(TEXT("targetName"), Report.TargetName),
				FOpticsJsonMetric::Bool(TEXT("usedHardwareRhi"), Report.bUsedHardwareRhi),
				FOpticsJsonMetric::Number(TEXT("inspectedSkinComponentCount"), Report.InspectedSkinComponentCount),
				FOpticsJsonMetric::Number(TEXT("referenceSkinChroma"), Report.ReferenceSkinChroma),
				FOpticsJsonMetric::Number(TEXT("pelvisZoneChroma"), Report.PelvisZoneChroma),
				FOpticsJsonMetric::Number(TEXT("pelvisToSkinChromaRatio"), Report.PelvisToSkinChromaRatio),
				FOpticsJsonMetric::Number(TEXT("pelvisToSkinAlbedoDelta"), Report.PelvisToSkinAlbedoDelta),
				FOpticsJsonMetric::Number(TEXT("maxGarmentHorizonNormalStepDeg"), Report.MaxGarmentHorizonNormalStepDeg),
				FOpticsJsonMetric::Number(TEXT("maxGarmentHorizonRoughnessStep"), Report.MaxGarmentHorizonRoughnessStep),
				FOpticsJsonMetric::Number(TEXT("maxSubZoneNormalStuccoDeg"), Report.MaxSubZoneNormalStuccoDeg),
				FOpticsJsonMetric::Number(TEXT("activeUnderwearParamCount"), Report.ActiveUnderwearOrBodyHiderParams.Num())
			};
			Report.SummaryJson = BuildOpticsSummaryJson(
				TEXT("AuditCharacterBareSkinAndTexturePurity"),
				Report.bPassed,
				Report.FailureCode,
				Report.FailureCodes,
				Metrics,
				Report.TopOffenders,
				16);
		}

		if (!Config.OptionalDiagnosticStripPngPath.IsEmpty())
		{
			if (ComposeBareSkinDiagnosticStripPng(
				Config.OptionalDiagnosticStripPngPath,
				FrontGrid,
				BackGrid,
				Report,
				Config.MaxAllowedGarmentHorizonNormalStepDeg))
			{
				Report.DiagnosticStripPngPath = Config.OptionalDiagnosticStripPngPath;
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[ADO BareSkinOptics] %s (%d skin comps, HardwareRHI=%s): %s | RefChroma=%.3f PelvisChroma=%.3f Ratio=%.2f AlbedoDelta=%.3f | HorizonNorm=%.1f deg HorizonRough=%.2f (%s) | StuccoMax=%.1f deg Med=%.1f deg (%s) | ActiveParams=%d"),
			*Report.TargetName,
			Report.InspectedSkinComponentCount,
			Report.bUsedHardwareRhi ? TEXT("true") : TEXT("false"),
			Report.bPassed ? TEXT("PASS") : *FString::Join(Report.FailureCodes, TEXT("+")),
			Report.ReferenceSkinChroma,
			Report.PelvisZoneChroma,
			Report.PelvisToSkinChromaRatio,
			Report.PelvisToSkinAlbedoDelta,
			Report.MaxGarmentHorizonNormalStepDeg,
			Report.MaxGarmentHorizonRoughnessStep,
			Report.WorstGarmentImpressionHorizon.IsEmpty() ? TEXT("none") : *Report.WorstGarmentImpressionHorizon,
			Report.MaxSubZoneNormalStuccoDeg,
			Report.MedianSubZoneNormalRoughnessDeg,
			Report.WorstStuccoSubZoneLabel.IsEmpty() ? TEXT("none") : *Report.WorstStuccoSubZoneLabel,
			Report.ActiveUnderwearOrBodyHiderParams.Num());

		return Report;
	}
}

#endif // ADO_WITH_BARE_SKIN_OPTICS
