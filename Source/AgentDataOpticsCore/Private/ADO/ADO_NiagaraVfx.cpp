// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_NiagaraVfx.h"

#if ADO_WITH_NIAGARA_VFX

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "AssetCompilingManager.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "RenderingThread.h"
#include "UObject/UnrealType.h"

namespace ADO_NS
{
	namespace NiagaraVfxInternal
	{
		static void TryReflectiveBoolCall(UPrimitiveComponent* Comp, const TCHAR* FuncName, bool bArg)
		{
			if (!Comp) return;
			if (UFunction* Fn = Comp->FindFunction(FuncName))
			{
				struct FBoolParam { bool bVal; };
				if (Fn->ParmsSize == sizeof(FBoolParam) && Fn->GetReturnProperty() == nullptr)
				{
					FBoolParam P{ bArg };
					Comp->ProcessEvent(Fn, &P);
				}
			}
		}

		static bool TryReflectiveBoolGetter(UPrimitiveComponent* Comp, const TCHAR* FuncName, bool& OutVal)
		{
			if (!Comp) return false;
			if (UFunction* Fn = Comp->FindFunction(FuncName))
			{
				struct FBoolRet { bool bRet = false; };
				if (Fn->ParmsSize == sizeof(FBoolRet) && Fn->GetReturnProperty() != nullptr)
				{
					FBoolRet R;
					Comp->ProcessEvent(Fn, &R);
					OutVal = R.bRet;
					return true;
				}
			}
			return false;
		}

		static bool TryReflectiveBoolPropertyGet(const UPrimitiveComponent* Comp, const TCHAR* PropName, bool& OutVal)
		{
			if (!Comp) return false;
			if (const FBoolProperty* Prop = FindFProperty<FBoolProperty>(Comp->GetClass(), PropName))
			{
				OutVal = Prop->GetPropertyValue_InContainer(Comp);
				return true;
			}
			return false;
		}

		static bool TryReflectiveBoolPropertySet(UPrimitiveComponent* Comp, const TCHAR* PropName, bool bNewVal)
		{
			if (!Comp) return false;
			if (const FBoolProperty* Prop = FindFProperty<FBoolProperty>(Comp->GetClass(), PropName))
			{
				Prop->SetPropertyValue_InContainer(Comp, bNewVal);
				return true;
			}
			return false;
		}

		static bool HasNullNiagaraAssetProperty(const UPrimitiveComponent* Comp)
		{
			if (!Comp) return false;
			if (const FObjectPropertyBase* AssetProp = FindFProperty<FObjectPropertyBase>(Comp->GetClass(), TEXT("Asset")))
			{
				return AssetProp->GetObjectPropertyValue_InContainer(Comp) == nullptr;
			}
			return false;
		}

		static void TryReflectiveVoidCall(UPrimitiveComponent* Comp, const TCHAR* FuncName)
		{
			if (!Comp) return;
			if (UFunction* Fn = Comp->FindFunction(FuncName))
			{
				if (Fn->ParmsSize == 0 && Fn->GetReturnProperty() == nullptr)
				{
					Comp->ProcessEvent(Fn, nullptr);
				}
			}
		}

		static void FlushPendingNiagaraActivation(UPrimitiveComponent* Comp)
		{
			if (!IsValid(Comp) || !Comp->IsVisible() || Comp->IsActive() || !Comp->IsComponentTickEnabled())
			{
				return;
			}
			TWeakObjectPtr<UPrimitiveComponent> WeakComp(Comp);
			FScopedIntCVarOverrides ScopedNiagaraCVars(/*bInFlushBeforeAndAfter=*/true);
			ScopedNiagaraCVars.OverrideIntIf(TEXT("fx.Niagara.ForceWaitForCompilationOnActivate"), 0, 1);
			ScopedNiagaraCVars.OverrideIntIfNotEqual(TEXT("r.PSOPrecaching"), 0);
			const bool bPrevAutoActivate = Comp->bAutoActivate;
			Comp->bAutoActivate = false;
			ON_SCOPE_EXIT
			{
				if (UPrimitiveComponent* LiveComp = WeakComp.Get(); IsValid(LiveComp))
				{
					LiveComp->bAutoActivate = bPrevAutoActivate;
				}
			};

			FAssetCompilingManager::Get().FinishAllCompilation();
			Comp->TickComponent(0.033f, LEVELTICK_All, nullptr);
			if (UPrimitiveComponent* LiveComp = WeakComp.Get(); IsValid(LiveComp))
			{
				if (UWorld* W = LiveComp->GetWorld())
				{
					W->SendAllEndOfFrameUpdates();
				}
			}
			FlushRenderingCommands();
		}

		static bool TryAdvanceNiagaraSimulation(UPrimitiveComponent* Comp, int32 TickCount, float TickDeltaSeconds, bool bInitialWarmup)
		{
			if (!IsValid(Comp) || TickCount <= 0) return false;
			UFunction* AdvFn = Comp->FindFunction(TEXT("AdvanceSimulation"));
			struct FAdvanceSimParams
			{
				int32 TickCount;
				float TickDeltaSeconds;
			};
			if (!AdvFn || AdvFn->ParmsSize != sizeof(FAdvanceSimParams) || AdvFn->GetReturnProperty() != nullptr) return false;

			TWeakObjectPtr<UPrimitiveComponent> WeakComp(Comp);
			if (bInitialWarmup)
			{
				FScopedIntCVarOverrides ScopedWarmupCVars(/*bInFlushBeforeAndAfter=*/true);
				ScopedWarmupCVars.OverrideIntIf(TEXT("fx.Niagara.ForceWaitForCompilationOnActivate"), 0, 1);
				ScopedWarmupCVars.OverrideIntIfNotEqual(TEXT("r.PSOPrecaching"), 0);

				FAssetCompilingManager::Get().FinishAllCompilation();
				// Solo mode + synchronous ReinitializeSystem guarantees SystemInstanceController initializes immediately
				// even in single-frame Python/Editor worlds without waiting for FNiagaraWorldManager::Tick!
				TryReflectiveBoolCall(Comp, TEXT("SetForceSolo"), true);
				TryReflectiveVoidCall(Comp, TEXT("ReinitializeSystem"));
				if (!WeakComp.IsValid()) return false;
			}

			// Do NOT call Comp->TickComponent() after AdvanceSimulation(): UE 5.9 UNiagaraComponent::TickComponent
			// resets DesiredAge / DesiredAgeNoSeek (Sequencer-driven) systems back to DesiredAge (NiagaraComponent.cpp:1013-1025).
			FAdvanceSimParams Params{ TickCount, TickDeltaSeconds };
			Comp->ProcessEvent(AdvFn, &Params);
			if (!WeakComp.IsValid()) return false;
			Comp->MarkRenderDynamicDataDirty();
			if (UWorld* W = Comp->GetWorld())
			{
				W->SendAllEndOfFrameUpdates();
			}
			FlushRenderingCommands();
			return WeakComp.IsValid();
		}
	}

	FNiagaraVfxOpticsReport RunNiagaraVfxDataOptics(
		UPrimitiveComponent* VfxComponent,
		int32 Resolution,
		float MaxAllowedBoundsSpanCm,
		float MaxAllowedPeakHdrLuminance,
		float MaxAllowedOverbrightRatio,
		const FString& OptionalDiagnosticStripPngPath)
	{
		FNiagaraVfxOpticsReport Report;
		if (!IsValid(VfxComponent) || !VfxComponent->GetWorld())
		{
			Report.SummaryLog = TEXT("[AgentDataOptics — NiagaraVfx] Failed: VfxComponent or World is null.");
			return Report;
		}

		TWeakObjectPtr<UPrimitiveComponent> WeakVfxComp(VfxComponent);
		Report.ComponentName = VfxComponent->GetName();
		const int32 SafeRes = FMath::Clamp(Resolution, 128, 1024);

		// Construct FCaptureSession FIRST so r.AsyncPipelineCompile=0 and r.PSOPrecaching=0 are active
		// before Niagara creates its SceneProxy or compiles its sprite/mesh/ribbon material shaders!
		FCaptureSession Session(VfxComponent->GetWorld(), SafeRes);
		Report.bUsedHardwareRhi = Session.HasHardwareRhi();

		const bool bIsNiagaraLike = (VfxComponent->FindFunction(TEXT("AdvanceSimulation")) != nullptr);
		if (bIsNiagaraLike && IsRunningCommandlet() && Report.bUsedHardwareRhi)
		{
			Report.FailureCode = TEXT("VFX_NIAGARA_DISABLED_IN_COMMANDLET");
			Report.SummaryLog = TEXT("[AgentDataOptics — NiagaraVfx] UE 5.9 FNiagaraWorldManager does not activate Niagara simulations inside commandlet worlds; run via UnrealEditor.exe -RenderOffscreen -ExecutePythonScript=... or inside Editor/MCP.");
			return Report;
		}

		// Save & suppress bAutoDestroy BEFORE any activation/simulation tick so short one-shot bursts
		// (< 0.46s) or non-renderable ticks never call DestroyComponent() on the caller's UNiagaraComponent
		// mid-audit (NiagaraComponent.cpp:1343-1350, 1897-1903).
		bool bSavedAutoDestroy = false;
		const bool bHasAutoDestroyProp = bIsNiagaraLike && NiagaraVfxInternal::TryReflectiveBoolPropertyGet(VfxComponent, TEXT("bAutoDestroy"), bSavedAutoDestroy);
		bool bSavedForceSolo = false;
		const bool bHasForceSoloState = bIsNiagaraLike && NiagaraVfxInternal::TryReflectiveBoolGetter(VfxComponent, TEXT("GetForceSolo"), bSavedForceSolo);
		bool bSavedPaused = false;
		const bool bHasPausedState = bIsNiagaraLike && NiagaraVfxInternal::TryReflectiveBoolGetter(VfxComponent, TEXT("IsPaused"), bSavedPaused);
		const bool bSavedTickEnabled = VfxComponent->IsComponentTickEnabled();

		if (bHasAutoDestroyProp && bSavedAutoDestroy)
		{
			NiagaraVfxInternal::TryReflectiveBoolPropertySet(VfxComponent, TEXT("bAutoDestroy"), false);
		}

		ON_SCOPE_EXIT
		{
			UPrimitiveComponent* LiveComp = WeakVfxComp.Get();
			if (!IsValid(LiveComp))
			{
				FlushRenderingCommands();
				return;
			}
			if (bHasAutoDestroyProp && bSavedAutoDestroy)
			{
				NiagaraVfxInternal::TryReflectiveBoolPropertySet(LiveComp, TEXT("bAutoDestroy"), true);
			}
			if (bHasForceSoloState && !bSavedForceSolo)
			{
				NiagaraVfxInternal::TryReflectiveBoolCall(LiveComp, TEXT("SetForceSolo"), false);
			}
			if (bHasPausedState && bSavedPaused)
			{
				NiagaraVfxInternal::TryReflectiveBoolCall(LiveComp, TEXT("SetPaused"), true);
			}
			LiveComp->SetComponentTickEnabled(bSavedTickEnabled);
			if (UWorld* RestoreW = LiveComp->GetWorld())
			{
				RestoreW->SendAllEndOfFrameUpdates();
			}
			FlushRenderingCommands();
		};

		// Skip Niagara activation & simulation ticks under -NullRHI (!HasHardwareRhi): UE 5.9
		// UNiagaraComponent::ActivateInternal() immediately destroys or refuses activation when !FApp::CanEverRender().
		if (bIsNiagaraLike && Report.bUsedHardwareRhi)
		{
			NiagaraVfxInternal::FlushPendingNiagaraActivation(VfxComponent);
			if (!WeakVfxComp.IsValid())
			{
				Report.FailureCode = TEXT("VFX_CAPTURE_FAILED");
				Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — NiagaraVfx] %s was destroyed during pending activation."), *Report.ComponentName);
				return Report;
			}
		}
		const bool bOwnerHidden = (VfxComponent->GetOwner() != nullptr) && VfxComponent->GetOwner()->IsHidden();
		const bool bEmitterActiveAndVisible = VfxComponent->IsVisible() && !VfxComponent->bHiddenInGame && !bOwnerHidden && (!bIsNiagaraLike || VfxComponent->IsActive());
		const bool bHasNullNiagaraAsset = bIsNiagaraLike && NiagaraVfxInternal::HasNullNiagaraAssetProperty(VfxComponent);

		// Brief early warmup (~0.066s across 2 ticks) so short one-shot Niagara bursts (< 0.40s lifetime)
		// are still alive when VfxAov0 is captured, while looping emitters have spawned initial particles.
		if (bIsNiagaraLike && bEmitterActiveAndVisible && Report.bUsedHardwareRhi)
		{
			if (!NiagaraVfxInternal::TryAdvanceNiagaraSimulation(VfxComponent, 2, 0.033f, /*bInitialWarmup=*/true) || !WeakVfxComp.IsValid())
			{
				Report.FailureCode = TEXT("VFX_CAPTURE_FAILED");
				Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — NiagaraVfx] %s was destroyed during initial warmup."), *Report.ComponentName);
				return Report;
			}
			VfxComponent->UpdateBounds();
		}

		const FBoxSphereBounds BSB = VfxComponent->CalcBounds(VfxComponent->GetComponentTransform());
		const FBox Bounds = BSB.GetBox();
		const bool bFiniteCoords = Bounds.IsValid &&
			!Bounds.Min.ContainsNaN() && !Bounds.Max.ContainsNaN() &&
			FMath::IsFinite(Bounds.Min.X) && FMath::IsFinite(Bounds.Min.Y) && FMath::IsFinite(Bounds.Min.Z) &&
			FMath::IsFinite(Bounds.Max.X) && FMath::IsFinite(Bounds.Max.Y) && FMath::IsFinite(Bounds.Max.Z);
		const double RawSpanD = bFiniteCoords ? Bounds.GetSize().Size() : 0.0;
		const FVector RawCenter = bFiniteCoords ? Bounds.GetCenter() : FVector::ZeroVector;
		const bool bFiniteCenter = bFiniteCoords && !RawCenter.ContainsNaN() &&
			FMath::IsFinite(RawCenter.X) && FMath::IsFinite(RawCenter.Y) && FMath::IsFinite(RawCenter.Z);
		const bool bBoundsHasNonFinite = Bounds.IsValid && (!bFiniteCoords || !bFiniteCenter || !FMath::IsFinite(RawSpanD) || RawSpanD > static_cast<double>(FLT_MAX) * 0.5);
		const bool bFiniteBounds = Bounds.IsValid && !bBoundsHasNonFinite;
		// Report finite sentinel (-1.0f) when valid bounds contain NaN/Inf so BoundsSpanCm is never misleadingly 0.0 or unserializable +Inf
		Report.BoundsSpanCm = bFiniteBounds ? static_cast<float>(RawSpanD) : (bBoundsHasNonFinite ? -1.0f : 0.0f);
		Report.bDetectedBoundsExplosion = bBoundsHasNonFinite || !FMath::IsFinite(Report.BoundsSpanCm) || Report.BoundsSpanCm < 0.0f || Report.BoundsSpanCm > MaxAllowedBoundsSpanCm;

		const FVector CompLoc = VfxComponent->GetComponentLocation();
		const FVector SafeFallbackCenter = (!CompLoc.ContainsNaN() && FMath::IsFinite(CompLoc.X) && FMath::IsFinite(CompLoc.Y) && FMath::IsFinite(CompLoc.Z))
			? CompLoc
			: FVector::ZeroVector;
		const FVector Center = (bFiniteBounds && RawSpanD > 1.0 && RawSpanD <= MaxAllowedBoundsSpanCm) ? Bounds.GetCenter() : SafeFallbackCenter;
		const float MaxFrameSpan = FMath::Max(1500.0f, MaxAllowedBoundsSpanCm);
		const float SafeSpan = (bFiniteBounds && FMath::IsFinite(Report.BoundsSpanCm) && Report.BoundsSpanCm > 0.0f)
			? FMath::Clamp(Report.BoundsSpanCm, 80.0f, MaxFrameSpan)
			: 200.0f;
		const FVector CamLoc = Center + FVector(0.0, SafeSpan * 1.9, SafeSpan * 0.25);
		const FRotator CamRot = (Center - CamLoc).Rotation();

		// UE 5.9 Stateless/Lightweight Niagara emitters defer GPU compute dispatch until main-viewport OnPreInitViews,
		// which USceneCaptureComponent2D skips. Temporarily raising CPUThreshold forces synchronous CPU-to-GPU buffer
		// population inside GetDataBuffer so Stateless emitters render identically in offscreen SceneCaptures!
		FScopedIntCVarOverrides ScopedStatelessCVars(/*bInFlushBeforeAndAfter=*/true);
		ScopedStatelessCVars.OverrideIntIfLess(TEXT("fx.NiagaraStateless.ComputeManager.CPUThreshold"), 100000);

		FAovFrame BgAov, VfxAov0, VfxAov1;
		bool bGpuCaptureFailed = false;
		if (Session.HasHardwareRhi())
		{
			// Flush sprite/ribbon/mesh material shader compilation & PSOs on cold-start first Niagara capture
			Session.PrepareFrameForComponents({ VfxComponent });

			FCaptureShowFlagOverrides HdrFlags;
			HdrFlags.bWarmupVirtualTextures = false;

			// Capture background with empty ShowOnlyList (never toggle SetVisibility(false), which can cull/reset Niagara!)
			const bool bGotBg = Session.CaptureHdrPassWithShowFlags({}, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, HdrFlags, BgAov.HdrColorPixels);
			if (!bGotBg)
			{
				bGpuCaptureFailed = true;
			}
			else if (bEmitterActiveAndVisible)
			{
				// Warm up 1 frame so GPU compute sim emitters & sprite PSOs dispatch before reading early VfxAov0 (~0.066s)
				Session.WarmupVirtualTextures({ VfxComponent }, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, 1);
				if (!WeakVfxComp.IsValid())
				{
					bGpuCaptureFailed = true;
				}
				else
				{
					Session.PrepareFrameForComponents({ VfxComponent });
					const bool bGot0 = Session.CaptureHdrPassWithShowFlags({ VfxComponent }, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, HdrFlags, VfxAov0.HdrColorPixels);

					// Advance to mid-life (~0.33s) for VfxAov1 so looping fountains & expanding emitters show clear motion and bounds growth
					if (bIsNiagaraLike)
					{
						NiagaraVfxInternal::TryAdvanceNiagaraSimulation(VfxComponent, 8, 0.033f, /*bInitialWarmup=*/false);
						if (WeakVfxComp.IsValid())
						{
							VfxComponent->UpdateBounds();
							const FBox MidBounds = VfxComponent->CalcBounds(VfxComponent->GetComponentTransform()).GetBox();
							const bool bMidFinite = MidBounds.IsValid &&
								!MidBounds.Min.ContainsNaN() && !MidBounds.Max.ContainsNaN() &&
								FMath::IsFinite(MidBounds.Min.X) && FMath::IsFinite(MidBounds.Min.Y) && FMath::IsFinite(MidBounds.Min.Z) &&
								FMath::IsFinite(MidBounds.Max.X) && FMath::IsFinite(MidBounds.Max.Y) && FMath::IsFinite(MidBounds.Max.Z);
							const double MidSpanD = bMidFinite ? MidBounds.GetSize().Size() : 0.0;
							if (MidBounds.IsValid && (!bMidFinite || !FMath::IsFinite(MidSpanD) || MidSpanD > static_cast<double>(FLT_MAX) * 0.5))
							{
								Report.BoundsSpanCm = -1.0f;
								Report.bDetectedBoundsExplosion = true;
							}
							else if (bMidFinite && Report.BoundsSpanCm >= 0.0f)
							{
								Report.BoundsSpanCm = FMath::Max(Report.BoundsSpanCm, static_cast<float>(MidSpanD));
								if (Report.BoundsSpanCm > MaxAllowedBoundsSpanCm)
								{
									Report.bDetectedBoundsExplosion = true;
								}
							}
						}
					}
					else
					{
						VfxComponent->TickComponent(0.05f, LEVELTICK_All, nullptr);
					}
					const bool bGot1 = WeakVfxComp.IsValid() &&
						Session.CaptureHdrPassWithShowFlags({ VfxComponent }, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, HdrFlags, VfxAov1.HdrColorPixels);
					if (!bGot0 || !bGot1)
					{
						bGpuCaptureFailed = true;
					}
				}
			}
			else
			{
				VfxAov0 = BgAov;
				VfxAov1 = BgAov;
			}
		}
		else if (bEmitterActiveAndVisible && !bHasNullNiagaraAsset)
		{
			// Software fallback (-NullRHI): rasterize extracted primitive geometry if present, else rely on finite bounds check
			FActualGpuMeshReadbackData Geom;
			if (ExtractActualWorldGeometryForPrimitive(VfxComponent, Geom) && Geom.WorldPositions.Num() > 0)
			{
				FCaptureSession::SoftwareRasterizeAovFrame({ &Geom }, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, SafeRes, VfxAov0);
				VfxAov1 = VfxAov0;
			}
		}

		const int32 TotalPx = SafeRes * SafeRes;
		int32 ActivePx = 0;
		int32 OverbrightPx = 0;
		double TemporalSqSum = 0.0;
		int32 TemporalCount = 0;

		if (!bGpuCaptureFailed && bEmitterActiveAndVisible && VfxAov0.HdrColorPixels.Num() == TotalPx)
		{
			const bool bHasBg = (BgAov.HdrColorPixels.Num() == TotalPx);
			const bool bHasAov1 = (VfxAov1.HdrColorPixels.Num() == TotalPx);
			for (int32 i = 0; i < TotalPx; ++i)
			{
				const FLinearColor Bg = bHasBg ? BgAov.HdrColorPixels[i] : FLinearColor::Black;
				const bool bBgFinite = FMath::IsFinite(Bg.R) && FMath::IsFinite(Bg.G) && FMath::IsFinite(Bg.B);
				const FLinearColor SafeBg = bBgFinite ? Bg : FLinearColor::Black;

				const FLinearColor& C0 = VfxAov0.HdrColorPixels[i];
				const bool bC0Finite = FMath::IsFinite(C0.R) && FMath::IsFinite(C0.G) && FMath::IsFinite(C0.B);
				const FLinearColor C1 = bHasAov1 ? VfxAov1.HdrColorPixels[i] : C0;
				const bool bC1Finite = !bHasAov1 || (FMath::IsFinite(C1.R) && FMath::IsFinite(C1.G) && FMath::IsFinite(C1.B));

				// Count at most 1 NaN/Inf per pixel across the two passes (and ignore NaNs already present in empty background sky)
				if ((!bC0Finite || !bC1Finite) && bBgFinite)
				{
					++Report.NanOrInfPixelCount;
					continue;
				}
				if (!bC0Finite && !bC1Finite) continue;

				const float Diff0 = bC0Finite ? (FMath::Abs(C0.R - SafeBg.R) + FMath::Abs(C0.G - SafeBg.G) + FMath::Abs(C0.B - SafeBg.B)) : 0.0f;
				const float Diff1 = (bHasAov1 && bC1Finite) ? (FMath::Abs(C1.R - SafeBg.R) + FMath::Abs(C1.G - SafeBg.G) + FMath::Abs(C1.B - SafeBg.B)) : 0.0f;
				if (Diff0 > 0.03f || Diff1 > 0.03f)
				{
					++ActivePx;
					const float BgLum = LinearLuminance(SafeBg);
					const float ExcessLum0 = (Diff0 > 0.03f && bC0Finite) ? FMath::Max(0.0f, LinearLuminance(C0) - BgLum) : 0.0f;
					const float ExcessLum1 = (Diff1 > 0.03f && bHasAov1 && bC1Finite) ? FMath::Max(0.0f, LinearLuminance(C1) - BgLum) : 0.0f;
					const float PeakPxLum = FMath::Max(ExcessLum0, ExcessLum1);
					Report.PeakHdrLuminance = FMath::Max(Report.PeakHdrLuminance, PeakPxLum);
					if (PeakPxLum > MaxAllowedPeakHdrLuminance * 0.5f)
					{
						++OverbrightPx;
					}
					if (bHasAov1 && bC0Finite && bC1Finite)
					{
						const double dR = C1.R - C0.R, dG = C1.G - C0.G, dB = C1.B - C0.B;
						TemporalSqSum += (dR * dR + dG * dG + dB * dB) / 3.0;
						++TemporalCount;
					}
				}
			}
		}
		else if (!bGpuCaptureFailed && bEmitterActiveAndVisible && VfxAov0.DepthPixels.Num() == TotalPx)
		{
			const float MaxFg = SafeSpan * 6.0f;
			for (int32 i = 0; i < TotalPx; ++i)
			{
				const float D = VfxAov0.DepthPixels[i].R;
				if (FMath::IsFinite(D) && D > 0.5f && D < MaxFg)
				{
					++ActivePx;
				}
			}
		}

		Report.DifferentialActivePixelCount = ActivePx;
		Report.ActiveScreenCoverageRatio = static_cast<float>(ActivePx) / static_cast<float>(FMath::Max(1, TotalPx));
		Report.OverbrightPixelRatio = (ActivePx > 0) ? static_cast<float>(OverbrightPx) / static_cast<float>(ActivePx) : 0.0f;
		Report.TemporalDeltaRms = (TemporalCount > 0) ? static_cast<float>(FMath::Sqrt(TemporalSqSum / static_cast<double>(TemporalCount))) : 0.0f;

		Report.bDetectedNanOrInfPixels = (Report.NanOrInfPixelCount > 0);
		Report.bDetectedOverbrightBlowout = (Report.PeakHdrLuminance > MaxAllowedPeakHdrLuminance || Report.OverbrightPixelRatio > MaxAllowedOverbrightRatio);
		Report.bDetectedInvisibleOrDeadEmitter = !Report.bDetectedNanOrInfPixels && (
			!bEmitterActiveAndVisible ||
			(!Report.bUsedHardwareRhi && bHasNullNiagaraAsset) ||
			(Report.bUsedHardwareRhi && ActivePx == 0) ||
			(!Report.bUsedHardwareRhi && !Report.bDetectedBoundsExplosion && Report.BoundsSpanCm < 0.1f && ActivePx == 0));

		if (bGpuCaptureFailed) Report.FailureCode = TEXT("VFX_CAPTURE_FAILED");
		else if (Report.bDetectedNanOrInfPixels) Report.FailureCode = TEXT("VFX_NAN_OR_INF_SHADER_EXPLOSION");
		else if (Report.bDetectedBoundsExplosion) Report.FailureCode = TEXT("VFX_BOUNDS_EXPLOSION");
		else if (Report.bDetectedInvisibleOrDeadEmitter) Report.FailureCode = TEXT("VFX_INVISIBLE_OR_DEAD_EMITTER");
		else if (Report.bDetectedOverbrightBlowout) Report.FailureCode = TEXT("VFX_HDR_BLOOM_BLOWOUT");

		Report.bPassed = Report.FailureCode.IsEmpty();

		if (!OptionalDiagnosticStripPngPath.IsEmpty())
		{
			const int32 W = SafeRes * 2;
			const int32 H = SafeRes + 36;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(16, 18, 22, 255), W * H);
			for (int32 y = 0; y < SafeRes; ++y)
			{
				for (int32 x = 0; x < SafeRes; ++x)
				{
					const int32 Idx = y * SafeRes + x;
					const FLinearColor C0 = VfxAov0.HdrColorPixels.IsValidIndex(Idx) ? VfxAov0.HdrColorPixels[Idx] : FLinearColor::Black;
					const bool bC0Finite = FMath::IsFinite(C0.R) && FMath::IsFinite(C0.G) && FMath::IsFinite(C0.B);
					const FLinearColor C1 = VfxAov1.HdrColorPixels.IsValidIndex(Idx) ? VfxAov1.HdrColorPixels[Idx] : C0;
					const bool bC1Finite = FMath::IsFinite(C1.R) && FMath::IsFinite(C1.G) && FMath::IsFinite(C1.B);
					const FLinearColor Bg = BgAov.HdrColorPixels.IsValidIndex(Idx) ? BgAov.HdrColorPixels[Idx] : FLinearColor::Black;
					const bool bBgFinite = FMath::IsFinite(Bg.R) && FMath::IsFinite(Bg.G) && FMath::IsFinite(Bg.B);
					const FLinearColor SafeBg = bBgFinite ? Bg : FLinearColor::Black;
					const bool bNan = !bC0Finite || !bC1Finite;
					Canvas[y * W + x] = bNan ? FColor(255, 0, 255, 255) : TonemapAcesToSrgb(C0);
					const float Diff = bNan ? 1.0f : FMath::Clamp(
						FMath::Max(
							FMath::Abs(C0.R - SafeBg.R) + FMath::Abs(C0.G - SafeBg.G) + FMath::Abs(C0.B - SafeBg.B),
							FMath::Abs(C1.R - SafeBg.R) + FMath::Abs(C1.G - SafeBg.G) + FMath::Abs(C1.B - SafeBg.B)) * 0.5f,
						0.0f, 1.0f);
					Canvas[y * W + (SafeRes + x)] = bNan
						? FColor(255, 0, 255, 255)
						: FColor(static_cast<uint8>(Diff * 255.0f), static_cast<uint8>(Diff * 180.0f), static_cast<uint8>(Diff * 40.0f), 255);
				}
			}
			DrawBitmapText(Canvas, W, H, TEXT("1: VFX HDR"), 8, 8, FColor(235, 240, 248, 255), 1);
			DrawBitmapText(Canvas, W, H, TEXT("2: DIFFERENTIAL MASK"), SafeRes + 8, 8, FColor(235, 240, 248, 255), 1);
			DrawBitmapText(
				Canvas, W, H,
				FString::Printf(TEXT("VFX OPTICS: %s | ACTIVE=%d PX | PEAK=%.1f | BOUNDS=%.1fCM | NAN=%d"),
					Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
					Report.DifferentialActivePixelCount, Report.PeakHdrLuminance, Report.BoundsSpanCm, Report.NanOrInfPixelCount),
				8, SafeRes + 10, Report.bPassed ? FColor(60, 225, 115, 255) : FColor(245, 75, 75, 255), 1);
			if (SaveColorBufferToPng(OptionalDiagnosticStripPngPath, W, H, Canvas))
			{
				Report.DiagnosticStripPngPath = FPaths::ConvertRelativePathToFull(OptionalDiagnosticStripPngPath);
			}
		}

		Report.SummaryLog = FString::Printf(
			TEXT("[AgentDataOptics — NiagaraVfx] %s (%s, RHI=%s) | ActivePx=%d (%.1f%%) PeakHdr=%.2f Overbright=%.1f%% NanPx=%d Bounds=%.1fcm"),
			*Report.ComponentName, Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
			Report.bUsedHardwareRhi ? TEXT("GPU") : TEXT("CPU"),
			Report.DifferentialActivePixelCount, Report.ActiveScreenCoverageRatio * 100.0f,
			Report.PeakHdrLuminance, Report.OverbrightPixelRatio * 100.0f,
			Report.NanOrInfPixelCount, Report.BoundsSpanCm);
		return Report;
	}
}

#endif // ADO_WITH_NIAGARA_VFX
