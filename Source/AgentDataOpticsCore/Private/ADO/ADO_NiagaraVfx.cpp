// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_NiagaraVfx.h"

#if ADO_WITH_NIAGARA_VFX

#include "ADO/ADO_PngStrip.h"
#include "ADO/ADO_RhiGuards.h"

#include "AssetCompilingManager.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "FXSystem.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PipelineStateCache.h"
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
			PipelineStateCache::WaitForAllTasks();
			Comp->TickComponent(0.033f, LEVELTICK_All, nullptr);
			FAssetCompilingManager::Get().FinishAllCompilation();
			PipelineStateCache::WaitForAllTasks();
			if (UPrimitiveComponent* LiveComp = WeakComp.Get(); IsValid(LiveComp))
			{
				if (LiveComp->SceneProxy == nullptr && LiveComp->IsVisible() && LiveComp->IsActive())
				{
					LiveComp->MarkRenderStateDirty();
				}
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
				PipelineStateCache::WaitForAllTasks();
				// Solo mode + synchronous ReinitializeSystem guarantees SystemInstanceController initializes immediately
				// even in single-frame Python/Editor worlds without waiting for FNiagaraWorldManager::Tick!
				TryReflectiveBoolCall(Comp, TEXT("SetForceSolo"), true);
				TryReflectiveVoidCall(Comp, TEXT("ReinitializeSystem"));
				if (!WeakComp.IsValid()) return false;
				FAssetCompilingManager::Get().FinishAllCompilation();
				PipelineStateCache::WaitForAllTasks();
			}

			// Do NOT call Comp->TickComponent() after AdvanceSimulation(): UE 5.9 UNiagaraComponent::TickComponent
			// resets DesiredAge / DesiredAgeNoSeek (Sequencer-driven) systems back to DesiredAge (NiagaraComponent.cpp:1013-1025).
			FAdvanceSimParams Params{ TickCount, TickDeltaSeconds };
			Comp->ProcessEvent(AdvFn, &Params);
			if (!WeakComp.IsValid()) return false;
			Comp->MarkRenderDynamicDataDirty();
			if (Comp->SceneProxy == nullptr && Comp->IsVisible() && Comp->IsActive())
			{
				Comp->MarkRenderStateDirty();
			}
			if (UWorld* W = Comp->GetWorld())
			{
				W->SendAllEndOfFrameUpdates();
				// UE 5.9 SceneView.h:1971 returns AllowGPUParticleUpdate() == false for SceneCapture views, so
				// GPUComputeSim Niagara emitters (e.g. AttributeReaderTrails, GPU ribbons/sprites) queue PendingTicks
				// without executing during CaptureScene(). Resolve ONLY Niagara's FNiagaraGpuComputeDispatch interface
				// from FFXSystemSet (zero Niagara link dependency, never ticks Cascade's FFXSystem!) and pass dt=0.0f
				// to flush queued PendingTicks via ProcessPendingTicksFlush (NiagaraGpuComputeDispatch.cpp:101,189,345-530).
				if (W->FXSystem != nullptr)
				{
					static const FName NiagaraBatcherName(TEXT("FNiagaraGpuComputeDispatch"));
					if (FFXSystemInterface* NiagaraBatcher = W->FXSystem->GetInterface(NiagaraBatcherName))
					{
						NiagaraBatcher->Tick(W, 0.0f);
					}
				}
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
		if (!IsValid(VfxComponent) || VfxComponent->IsTemplate() || !VfxComponent->GetWorld())
		{
			Report.FailureCode = TEXT("VFX_CAPTURE_FAILED");
			Report.SummaryLog = TEXT("[AgentDataOptics — NiagaraVfx] Failed: VfxComponent is null, invalid, a template/CDO, or has no World.");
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
		bool bForcedSoloForAudit = false;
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
			if (bForcedSoloForAudit)
			{
				NiagaraVfxInternal::TryReflectiveBoolCall(LiveComp, TEXT("SetForceSolo"), false);
			}
			if (bHasPausedState && bSavedPaused)
			{
				NiagaraVfxInternal::TryReflectiveBoolCall(LiveComp, TEXT("SetPaused"), true);
			}
			// UNiagaraComponent strictly owns its own ComponentTickEnabled state (NiagaraComponent.cpp:945-952,
			// 1491, 1845, 4792: ensure(SystemInstanceController->IsSolo() == IsComponentTickEnabled())) across
			// activation, SetForceSolo(), and OnSystemComplete(), and this audit never toggles tick on Niagara.
			// Restore ComponentTickEnabled only on non-Niagara components (e.g. Cascade UParticleSystemComponent).
			if (!bIsNiagaraLike)
			{
				LiveComp->SetComponentTickEnabled(bSavedTickEnabled);
			}
			if (UWorld* RestoreW = LiveComp->GetWorld())
			{
				RestoreW->SendAllEndOfFrameUpdates();
			}
			FlushRenderingCommands();
		};

		// UE 5.9 Stateless/Lightweight Niagara emitters defer GPU compute dispatch until main-viewport OnPreInitViews,
		// and regular GPUComputeSim emitters skip updates in SceneCapture views (SceneView.h:1971).
		// Raise Stateless CPUThreshold AND configure TickFlush (Mode=1, MaxQueuedFrames=1) so W->FXSystem->Tick()
		// synchronously flushes GPU-compute Niagara ticks right after AdvanceSimulation()!
		FScopedIntCVarOverrides ScopedStatelessCVars(/*bInFlushBeforeAndAfter=*/true);
		if (Report.bUsedHardwareRhi)
		{
			ScopedStatelessCVars.OverrideIntIfLess(TEXT("fx.NiagaraStateless.ComputeManager.CPUThreshold"), 100000);
			ScopedStatelessCVars.OverrideInt(TEXT("fx.Niagara.Batcher.TickFlush.Mode"), 1);
			ScopedStatelessCVars.OverrideInt(TEXT("fx.Niagara.Batcher.TickFlush.MaxQueuedFrames"), 1);
		}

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
			if (bHasForceSoloState && !bSavedForceSolo)
			{
				bForcedSoloForAudit = true;
			}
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

		FAovFrame BgAov, BgAov1, VfxAov0, VfxAov1, VfxAov1Next;
		bool bReframedMidLife = false;
		bool bZoomedFromFixedBounds = false;
		bool bGpuCaptureFailed = false;
		if (Session.HasHardwareRhi())
		{
			// Flush sprite/ribbon/mesh material shader compilation & PSOs on cold-start first Niagara capture
			Session.PrepareFrameForComponents({ VfxComponent });
			if (bIsNiagaraLike && bEmitterActiveAndVisible && WeakVfxComp.IsValid() && VfxComponent->SceneProxy == nullptr)
			{
				VfxComponent->MarkRenderStateDirty();
				Session.PrepareFrameForComponents({ VfxComponent });
			}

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
				// Warm up 2 frames so GPU compute sim emitters & first-time sprite/mesh/ribbon PSOs dispatch before reading VfxAov0
				Session.WarmupVirtualTextures({ VfxComponent }, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, 2);
				if (!WeakVfxComp.IsValid())
				{
					bGpuCaptureFailed = true;
				}
				else
				{
					Session.PrepareFrameForComponents({ VfxComponent });
					const bool bGot0 = Session.CaptureHdrPassWithShowFlags({ VfxComponent }, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, HdrFlags, VfxAov0.HdrColorPixels);

					bool bHadEarlyActivePixels = false;
					if (bGot0 && VfxAov0.HdrColorPixels.Num() == SafeRes * SafeRes && BgAov.HdrColorPixels.Num() == SafeRes * SafeRes)
					{
						for (int32 EarlyIdx = 0; EarlyIdx < SafeRes * SafeRes; ++EarlyIdx)
						{
							const FLinearColor& C0 = VfxAov0.HdrColorPixels[EarlyIdx];
							const FLinearColor& B0 = BgAov.HdrColorPixels[EarlyIdx];
							if (!FMath::IsFinite(C0.R) || !FMath::IsFinite(C0.G) || !FMath::IsFinite(C0.B))
							{
								bHadEarlyActivePixels = true;
								break;
							}
							const FLinearColor SafeB0 = (FMath::IsFinite(B0.R) && FMath::IsFinite(B0.G) && FMath::IsFinite(B0.B)) ? B0 : FLinearColor::Black;
							if (FMath::Abs(C0.R - SafeB0.R) + FMath::Abs(C0.G - SafeB0.G) + FMath::Abs(C0.B - SafeB0.B) > 0.03f)
							{
								bHadEarlyActivePixels = true;
								break;
							}
						}
					}

					FVector CamLoc1 = CamLoc;
					FRotator CamRot1 = CamRot;
					FVector CamTarget1 = Center;
					float FrameSpan1 = SafeSpan;

					// Advance to mid-life (~0.33s) for VfxAov1 so looping fountains & expanding emitters show clear motion and bounds growth
					if (bIsNiagaraLike)
					{
						NiagaraVfxInternal::TryAdvanceNiagaraSimulation(VfxComponent, 8, 0.033f, /*bInitialWarmup=*/false);
						if (WeakVfxComp.IsValid())
						{
							VfxComponent->UpdateBounds();
							VfxComponent->MarkRenderTransformDirty();
							Session.PrepareFrameForComponents({ VfxComponent });
							if (WeakVfxComp.IsValid() && VfxComponent->SceneProxy == nullptr)
							{
								VfxComponent->MarkRenderStateDirty();
								Session.PrepareFrameForComponents({ VfxComponent });
							}
						}
						if (WeakVfxComp.IsValid())
						{
							const FBox MidBounds = VfxComponent->CalcBounds(VfxComponent->GetComponentTransform()).GetBox();
							const bool bMidFinite = MidBounds.IsValid &&
								!MidBounds.Min.ContainsNaN() && !MidBounds.Max.ContainsNaN() &&
								FMath::IsFinite(MidBounds.Min.X) && FMath::IsFinite(MidBounds.Min.Y) && FMath::IsFinite(MidBounds.Min.Z) &&
								FMath::IsFinite(MidBounds.Max.X) && FMath::IsFinite(MidBounds.Max.Y) && FMath::IsFinite(MidBounds.Max.Z);
							const double MidSpanD = bMidFinite ? MidBounds.GetSize().Size() : 0.0;
							const FVector MidCenter = bMidFinite ? MidBounds.GetCenter() : FVector::ZeroVector;
							const bool bMidFiniteCenter = bMidFinite && !MidCenter.ContainsNaN() &&
								FMath::IsFinite(MidCenter.X) && FMath::IsFinite(MidCenter.Y) && FMath::IsFinite(MidCenter.Z);
							if (MidBounds.IsValid && (!bMidFinite || !bMidFiniteCenter || !FMath::IsFinite(MidSpanD) || MidSpanD > static_cast<double>(FLT_MAX) * 0.5))
							{
								Report.BoundsSpanCm = -1.0f;
								Report.bDetectedBoundsExplosion = true;
							}
							else if (bMidFinite && bMidFiniteCenter && Report.BoundsSpanCm >= 0.0f)
							{
								Report.BoundsSpanCm = FMath::Max(Report.BoundsSpanCm, static_cast<float>(MidSpanD));
								if (Report.BoundsSpanCm > MaxAllowedBoundsSpanCm)
								{
									Report.bDetectedBoundsExplosion = true;
								}
								// Reframe VfxAov1 when an expanding or traveling emitter grows past the early 2-tick framing
								if (MidSpanD > 1.0 && MidSpanD <= MaxAllowedBoundsSpanCm)
								{
									const float MidSafeSpan = FMath::Clamp(static_cast<float>(MidSpanD), 80.0f, MaxFrameSpan);
									if (MidSafeSpan > SafeSpan * 1.25f || FVector::Distance(MidCenter, Center) > SafeSpan * 0.25f)
									{
										CamLoc1 = MidCenter + FVector(0.0, MidSafeSpan * 1.9, MidSafeSpan * 0.25);
										CamRot1 = (MidCenter - CamLoc1).Rotation();
										CamTarget1 = MidCenter;
										FrameSpan1 = MidSafeSpan;
										bReframedMidLife = true;
									}
								}
							}
						}
					}
					else
					{
						VfxComponent->TickComponent(0.05f, LEVELTICK_All, nullptr);
						if (WeakVfxComp.IsValid())
						{
							VfxComponent->UpdateBounds();
							VfxComponent->MarkRenderDynamicDataDirty();
							if (UWorld* W = VfxComponent->GetWorld())
							{
								W->SendAllEndOfFrameUpdates();
							}
							FlushRenderingCommands();
							if (WeakVfxComp.IsValid())
							{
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
					}

					bool bGot1 = false;
					if (WeakVfxComp.IsValid())
					{
						// When an emitter spawned zero particles during the early 2-tick warmup (e.g. SpawnRate fountains
						// or delayed emitters), its vertex-factory PSOs/shaders were never exercised during early warmup.
						// Warm up 2 frames + flush PSOs/frame counter now that mid-life particles actually exist!
						if (bIsNiagaraLike && (!bHadEarlyActivePixels || bReframedMidLife))
						{
							Session.WarmupVirtualTextures({ VfxComponent }, CamLoc1, CamRot1, /*bOrtho=*/false, 45.0f, 2);
							if (WeakVfxComp.IsValid())
							{
								Session.PrepareFrameForComponents({ VfxComponent });
							}
						}
						if (WeakVfxComp.IsValid())
						{
							if (bReframedMidLife)
							{
								const bool bGotBg1 = Session.CaptureHdrPassWithShowFlags({}, CamLoc1, CamRot1, /*bOrtho=*/false, 45.0f, HdrFlags, BgAov1.HdrColorPixels);
								const bool bGotMid1 = bGotBg1 && WeakVfxComp.IsValid() &&
									Session.CaptureHdrPassWithShowFlags({ VfxComponent }, CamLoc1, CamRot1, /*bOrtho=*/false, 45.0f, HdrFlags, VfxAov1.HdrColorPixels);
								bool bGotNext1 = true;
								if (bGotMid1 && bIsNiagaraLike)
								{
									// 1-tick follow-up from the exact same reframed camera so TemporalDeltaRms stays camera-invariant
									const bool bAdvOk = WeakVfxComp.IsValid() &&
										NiagaraVfxInternal::TryAdvanceNiagaraSimulation(VfxComponent, 1, 0.033f, /*bInitialWarmup=*/false);
									bGotNext1 = bAdvOk && WeakVfxComp.IsValid() &&
										Session.CaptureHdrPassWithShowFlags({ VfxComponent }, CamLoc1, CamRot1, /*bOrtho=*/false, 45.0f, HdrFlags, VfxAov1Next.HdrColorPixels);
									if (!bGotNext1)
									{
										VfxAov1Next.HdrColorPixels.Reset();
									}
								}
								bGot1 = bGotMid1 && bGotNext1;
							}
							else
							{
								bGot1 = Session.CaptureHdrPassWithShowFlags({ VfxComponent }, CamLoc, CamRot, /*bOrtho=*/false, 45.0f, HdrFlags, VfxAov1.HdrColorPixels);
							}
						}
					}

					// Adaptive Data-Optics Auto-Framing: production GPU Niagara systems commonly author wide
					// FixedBounds (e.g. +/-1000..1500 cm to prevent frustum culling) around small 50-200 cm effects,
					// pushing the initial camera 30-110 m away until active particles shrink to a tiny speck or 0 px.
					// Measure the actual screen-space footprint of differential pixels and re-capture at the derived
					// world diameter (or close hero range when 0 px at distant bounds) without altering BoundsSpanCm.
					if (bGot0 && bGot1 && WeakVfxComp.IsValid() && FrameSpan1 > 400.0f && VfxAov1.HdrColorPixels.Num() == SafeRes * SafeRes)
					{
						const TArray<FLinearColor>& CurBg = bReframedMidLife ? BgAov1.HdrColorPixels : BgAov.HdrColorPixels;
						const bool bScanMidNext = bReframedMidLife && (VfxAov1Next.HdrColorPixels.Num() == SafeRes * SafeRes);
						if (CurBg.Num() == SafeRes * SafeRes)
						{
							int32 MidActiveCnt = 0;
							int32 LatestFrameActiveCnt = 0;
							bool bMidHasNan = false;
							int32 MinX = SafeRes, MaxX = -1, MinY = SafeRes, MaxY = -1;
							for (int32 Py = 0; Py < SafeRes; ++Py)
							{
								for (int32 Px = 0; Px < SafeRes; ++Px)
								{
									const int32 Idx = Py * SafeRes + Px;
									const FLinearColor& C = VfxAov1.HdrColorPixels[Idx];
									const FLinearColor& B = CurBg[Idx];
									const bool bCFin = FMath::IsFinite(C.R) && FMath::IsFinite(C.G) && FMath::IsFinite(C.B);
									const bool bBFin = FMath::IsFinite(B.R) && FMath::IsFinite(B.G) && FMath::IsFinite(B.B);
									const FLinearColor CN = bScanMidNext ? VfxAov1Next.HdrColorPixels[Idx] : C;
									const bool bCNFin = !bScanMidNext || (FMath::IsFinite(CN.R) && FMath::IsFinite(CN.G) && FMath::IsFinite(CN.B));
									if ((!bCFin || !bCNFin) && bBFin)
									{
										bMidHasNan = true;
										continue;
									}
									if (!bCFin && !bCNFin) continue;
									const FLinearColor SafeB = bBFin ? B : FLinearColor::Black;
									const float Diff = bCFin ? (FMath::Abs(C.R - SafeB.R) + FMath::Abs(C.G - SafeB.G) + FMath::Abs(C.B - SafeB.B)) : 0.0f;
									const float DiffN = (bScanMidNext && bCNFin) ? (FMath::Abs(CN.R - SafeB.R) + FMath::Abs(CN.G - SafeB.G) + FMath::Abs(CN.B - SafeB.B)) : 0.0f;
									if (bScanMidNext ? (DiffN > 0.03f) : (Diff > 0.03f))
									{
										++LatestFrameActiveCnt;
									}
									if (Diff > 0.03f || DiffN > 0.03f)
									{
										++MidActiveCnt;
										MinX = FMath::Min(MinX, Px);
										MaxX = FMath::Max(MaxX, Px);
										MinY = FMath::Min(MinY, Py);
										MaxY = FMath::Max(MaxY, Py);
									}
								}
							}

							const int32 BBoxSpanPx = (MidActiveCnt > 0 && MaxX >= MinX && MaxY >= MinY)
								? FMath::Max(MaxX - MinX + 1, MaxY - MinY + 1)
								: 0;
							const bool bTinyFootprint = (MidActiveCnt > 0 && BBoxSpanPx < FMath::Max(16, SafeRes / 6));
							const bool bZeroAtDistantBounds = (MidActiveCnt == 0 && !bHadEarlyActivePixels && !bMidHasNan);
							if (!bMidHasNan && (bTinyFootprint || bZeroAtDistantBounds))
							{
								FVector TightCenter = SafeFallbackCenter;
								float TightSpan = 200.0f;
								if (bTinyFootprint)
								{
									const double CxNdc = ((static_cast<double>(MinX + MaxX) * 0.5 + 0.5) / static_cast<double>(SafeRes)) * 2.0 - 1.0;
									const double CyNdc = 1.0 - ((static_cast<double>(MinY + MaxY) * 0.5 + 0.5) / static_cast<double>(SafeRes)) * 2.0;
									const FRotationMatrix Basis1(CamRot1);
									const double CamDist1 = FVector::Distance(CamLoc1, CamTarget1);
									const double TanHalfFov = FMath::Tan(FMath::DegreesToRadians(45.0 * 0.5));
									TightCenter = CamTarget1
										+ Basis1.GetScaledAxis(EAxis::Y) * (CxNdc * CamDist1 * TanHalfFov)
										+ Basis1.GetScaledAxis(EAxis::Z) * (CyNdc * CamDist1 * TanHalfFov);
									const double ActiveFrac = static_cast<double>(FMath::Max(BBoxSpanPx, 4)) / static_cast<double>(SafeRes);
									const double VisibleWorldDiam = ActiveFrac * 2.0 * CamDist1 * TanHalfFov;
									TightSpan = FMath::Clamp(static_cast<float>(VisibleWorldDiam * 2.4), 120.0f, FrameSpan1 * 0.45f);
								}
								if (TightSpan < FrameSpan1 * 0.75f && !TightCenter.ContainsNaN())
								{
									const FVector TightCamLoc = TightCenter + FVector(0.0, TightSpan * 1.9, TightSpan * 0.25);
									const FRotator TightCamRot = (TightCenter - TightCamLoc).Rotation();
									if (bZeroAtDistantBounds && bIsNiagaraLike)
									{
										Session.WarmupVirtualTextures({ VfxComponent }, TightCamLoc, TightCamRot, /*bOrtho=*/false, 45.0f, 1);
										if (WeakVfxComp.IsValid())
										{
											Session.PrepareFrameForComponents({ VfxComponent });
										}
									}
									TArray<FLinearColor> ZoomBg, ZoomVfx1, ZoomVfx1Next;
									const bool bGotZoomBg = WeakVfxComp.IsValid() &&
										Session.CaptureHdrPassWithShowFlags({}, TightCamLoc, TightCamRot, /*bOrtho=*/false, 45.0f, HdrFlags, ZoomBg);
									const bool bGotZoom1 = bGotZoomBg && WeakVfxComp.IsValid() &&
										Session.CaptureHdrPassWithShowFlags({ VfxComponent }, TightCamLoc, TightCamRot, /*bOrtho=*/false, 45.0f, HdrFlags, ZoomVfx1);
									if (bGotZoom1 && ZoomBg.Num() == SafeRes * SafeRes && ZoomVfx1.Num() == SafeRes * SafeRes)
									{
										int32 ZoomActiveCnt = 0;
										bool bZoomHasNan = false;
										for (int32 zi = 0; zi < SafeRes * SafeRes; ++zi)
										{
											const FLinearColor& C = ZoomVfx1[zi];
											const FLinearColor& B = ZoomBg[zi];
											const bool bCFin = FMath::IsFinite(C.R) && FMath::IsFinite(C.G) && FMath::IsFinite(C.B);
											const bool bBFin = FMath::IsFinite(B.R) && FMath::IsFinite(B.G) && FMath::IsFinite(B.B);
											if (!bCFin && bBFin) { bZoomHasNan = true; continue; }
											if (!bCFin) continue;
											const FLinearColor SafeB = bBFin ? B : FLinearColor::Black;
											if (FMath::Abs(C.R - SafeB.R) + FMath::Abs(C.G - SafeB.G) + FMath::Abs(C.B - SafeB.B) > 0.03f)
											{
												++ZoomActiveCnt;
											}
										}
										// Compare ZoomVfx1 directly against LatestFrameActiveCnt (VfxAov1Next when bScanMidNext,
										// else VfxAov1) at the exact same frozen simulation timestamp, and require
										// ZoomActiveCnt >= MidActiveCnt so replacing {VfxAov1, VfxAov1Next} never regresses coverage.
										if (bZoomHasNan || (ZoomActiveCnt > LatestFrameActiveCnt && ZoomActiveCnt >= MidActiveCnt))
										{
											bool bGotZoomNext = false;
											if (bIsNiagaraLike)
											{
												const bool bAdvOk = WeakVfxComp.IsValid() &&
													NiagaraVfxInternal::TryAdvanceNiagaraSimulation(VfxComponent, 1, 0.033f, /*bInitialWarmup=*/false);
												bGotZoomNext = bAdvOk && WeakVfxComp.IsValid() &&
													Session.CaptureHdrPassWithShowFlags({ VfxComponent }, TightCamLoc, TightCamRot, /*bOrtho=*/false, 45.0f, HdrFlags, ZoomVfx1Next);
												if (!bGotZoomNext)
												{
													ZoomVfx1Next.Reset();
												}
											}
											else if (WeakVfxComp.IsValid())
											{
												VfxComponent->TickComponent(0.05f, LEVELTICK_All, nullptr);
												if (WeakVfxComp.IsValid())
												{
													VfxComponent->UpdateBounds();
													VfxComponent->MarkRenderDynamicDataDirty();
													if (UWorld* W = VfxComponent->GetWorld())
													{
														W->SendAllEndOfFrameUpdates();
													}
													FlushRenderingCommands();
												}
												bGotZoomNext = WeakVfxComp.IsValid() &&
													Session.CaptureHdrPassWithShowFlags({ VfxComponent }, TightCamLoc, TightCamRot, /*bOrtho=*/false, 45.0f, HdrFlags, ZoomVfx1Next);
												if (!bGotZoomNext)
												{
													ZoomVfx1Next.Reset();
												}
											}
											if (bGotZoomNext || bZoomHasNan)
											{
												BgAov1.HdrColorPixels = MoveTemp(ZoomBg);
												VfxAov1.HdrColorPixels = MoveTemp(ZoomVfx1);
												VfxAov1Next.HdrColorPixels = bGotZoomNext ? MoveTemp(ZoomVfx1Next) : TArray<FLinearColor>();
												bReframedMidLife = true;
												bZoomedFromFixedBounds = true;
											}
										}
									}
								}
							}
						}
					}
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
		int32 ActivePx0 = 0;
		int32 ActivePx1 = 0;
		int32 NanPx0 = 0;
		int32 NanPx1 = 0;
		int32 OverbrightPx = 0;
		float EffectiveOverbrightRatio = 0.0f;
		double TemporalSqSum = 0.0;
		int32 TemporalCount = 0;

		if (!bGpuCaptureFailed && bEmitterActiveAndVisible && VfxAov0.HdrColorPixels.Num() == TotalPx)
		{
			const bool bHasBg0 = (BgAov.HdrColorPixels.Num() == TotalPx);
			const bool bHasBg1 = bReframedMidLife ? (BgAov1.HdrColorPixels.Num() == TotalPx) : bHasBg0;
			const bool bHasAov1 = (VfxAov1.HdrColorPixels.Num() == TotalPx);
			const bool bHasAov1Next = bReframedMidLife && (VfxAov1Next.HdrColorPixels.Num() == TotalPx);

			if (bReframedMidLife)
			{
				// Evaluate Camera 0 (early) and Camera 1 (reframed mid-life) independently so distinct camera
				// viewpoints never mix pixel indices in ActiveScreenCoverageRatio or OverbrightPixelRatio!
				int32 OverbrightPx0 = 0;
				int32 OverbrightPx1 = 0;
				for (int32 i = 0; i < TotalPx; ++i)
				{
					// Camera 0 pass (VfxAov0 vs BgAov)
					{
						const FLinearColor Bg0 = bHasBg0 ? BgAov.HdrColorPixels[i] : FLinearColor::Black;
						const bool bBg0Finite = FMath::IsFinite(Bg0.R) && FMath::IsFinite(Bg0.G) && FMath::IsFinite(Bg0.B);
						const FLinearColor SafeBg0 = bBg0Finite ? Bg0 : FLinearColor::Black;
						const FLinearColor& C0 = VfxAov0.HdrColorPixels[i];
						const bool bC0Finite = FMath::IsFinite(C0.R) && FMath::IsFinite(C0.G) && FMath::IsFinite(C0.B);
						if (!bC0Finite && bBg0Finite)
						{
							++NanPx0;
						}
						else if (bC0Finite)
						{
							const float Diff0 = FMath::Abs(C0.R - SafeBg0.R) + FMath::Abs(C0.G - SafeBg0.G) + FMath::Abs(C0.B - SafeBg0.B);
							if (Diff0 > 0.03f)
							{
								++ActivePx0;
								const float ExcessLum0 = FMath::Max(0.0f, LinearLuminance(C0) - LinearLuminance(SafeBg0));
								Report.PeakHdrLuminance = FMath::Max(Report.PeakHdrLuminance, ExcessLum0);
								if (ExcessLum0 > MaxAllowedPeakHdrLuminance * 0.5f)
								{
									++OverbrightPx0;
								}
							}
						}
					}

					// Camera 1 pass (VfxAov1 + VfxAov1Next vs BgAov1)
					if (bHasAov1)
					{
						const FLinearColor Bg1 = bHasBg1 ? BgAov1.HdrColorPixels[i] : FLinearColor::Black;
						const bool bBg1Finite = FMath::IsFinite(Bg1.R) && FMath::IsFinite(Bg1.G) && FMath::IsFinite(Bg1.B);
						const FLinearColor SafeBg1 = bBg1Finite ? Bg1 : FLinearColor::Black;
						const FLinearColor& C1 = VfxAov1.HdrColorPixels[i];
						const bool bC1Finite = FMath::IsFinite(C1.R) && FMath::IsFinite(C1.G) && FMath::IsFinite(C1.B);
						const FLinearColor C1Next = bHasAov1Next ? VfxAov1Next.HdrColorPixels[i] : C1;
						const bool bC1NextFinite = !bHasAov1Next || (FMath::IsFinite(C1Next.R) && FMath::IsFinite(C1Next.G) && FMath::IsFinite(C1Next.B));
						if ((!bC1Finite || !bC1NextFinite) && bBg1Finite)
						{
							++NanPx1;
						}
						else if (bC1Finite || bC1NextFinite)
						{
							const float Diff1 = bC1Finite ? (FMath::Abs(C1.R - SafeBg1.R) + FMath::Abs(C1.G - SafeBg1.G) + FMath::Abs(C1.B - SafeBg1.B)) : 0.0f;
							const float Diff1Next = (bHasAov1Next && bC1NextFinite) ? (FMath::Abs(C1Next.R - SafeBg1.R) + FMath::Abs(C1Next.G - SafeBg1.G) + FMath::Abs(C1Next.B - SafeBg1.B)) : 0.0f;
							if (Diff1 > 0.03f || Diff1Next > 0.03f)
							{
								++ActivePx1;
								const float Bg1Lum = LinearLuminance(SafeBg1);
								const float ExcessLum1 = (Diff1 > 0.03f && bC1Finite) ? FMath::Max(0.0f, LinearLuminance(C1) - Bg1Lum) : 0.0f;
								const float ExcessLum1Next = (Diff1Next > 0.03f && bHasAov1Next && bC1NextFinite) ? FMath::Max(0.0f, LinearLuminance(C1Next) - Bg1Lum) : 0.0f;
								const float PeakPxLum1 = FMath::Max(ExcessLum1, ExcessLum1Next);
								Report.PeakHdrLuminance = FMath::Max(Report.PeakHdrLuminance, PeakPxLum1);
								if (PeakPxLum1 > MaxAllowedPeakHdrLuminance * 0.5f)
								{
									++OverbrightPx1;
								}
								if (bHasAov1Next && bC1Finite && bC1NextFinite)
								{
									const double dR = C1Next.R - C1.R, dG = C1Next.G - C1.G, dB = C1Next.B - C1.B;
									TemporalSqSum += (dR * dR + dG * dG + dB * dB) / 3.0;
									++TemporalCount;
								}
							}
						}
					}
				}
				Report.NanOrInfPixelCount = NanPx0 + NanPx1;
				ActivePx = FMath::Max(ActivePx0, ActivePx1);
				const float Ratio0 = (ActivePx0 > 0) ? (static_cast<float>(OverbrightPx0) / static_cast<float>(ActivePx0)) : 0.0f;
				const float Ratio1 = (ActivePx1 > 0) ? (static_cast<float>(OverbrightPx1) / static_cast<float>(ActivePx1)) : 0.0f;
				// When Cam1 zoomed in from wide FixedBounds or Cam0 captured only a tiny distant speck
				// (< Max(16, ActivePx1 / 8)), do not let Cam0's noisy denominator trigger false VFX_HDR_BLOOM_BLOWOUT
				// (PeakHdrLuminance was already updated from both passes).
				const bool bIgnoreDistantCam0Ratio = (ActivePx1 > 0) && (bZoomedFromFixedBounds || ActivePx0 < FMath::Max(16, ActivePx1 / 8));
				EffectiveOverbrightRatio = bIgnoreDistantCam0Ratio ? Ratio1 : FMath::Max(Ratio0, Ratio1);
			}
			else
			{
				for (int32 i = 0; i < TotalPx; ++i)
				{
					const FLinearColor Bg = bHasBg0 ? BgAov.HdrColorPixels[i] : FLinearColor::Black;
					const bool bBgFinite = FMath::IsFinite(Bg.R) && FMath::IsFinite(Bg.G) && FMath::IsFinite(Bg.B);
					const FLinearColor SafeBg = bBgFinite ? Bg : FLinearColor::Black;

					const FLinearColor& C0 = VfxAov0.HdrColorPixels[i];
					const bool bC0Finite = FMath::IsFinite(C0.R) && FMath::IsFinite(C0.G) && FMath::IsFinite(C0.B);
					const FLinearColor C1 = bHasAov1 ? VfxAov1.HdrColorPixels[i] : C0;
					const bool bC1Finite = !bHasAov1 || (FMath::IsFinite(C1.R) && FMath::IsFinite(C1.G) && FMath::IsFinite(C1.B));

					// Count at most 1 NaN/Inf per pixel across the two passes (ignoring NaNs already present in empty background sky)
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
				EffectiveOverbrightRatio = (ActivePx > 0) ? (static_cast<float>(OverbrightPx) / static_cast<float>(ActivePx)) : 0.0f;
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
		Report.OverbrightPixelRatio = EffectiveOverbrightRatio;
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
			const int32 H = SafeRes + 42;
			TArray<FColor> Canvas;
			Canvas.Init(FColor(16, 18, 22, 255), W * H);
			// Choose one consistent camera for the PNG strip so Panel 1, Panel 2, and NaN overlays never mix cameras
			const bool bUseCam1Strip = bReframedMidLife &&
				(VfxAov1.HdrColorPixels.Num() == TotalPx) &&
				(BgAov1.HdrColorPixels.Num() == TotalPx) &&
				(NanPx1 > 0 || (NanPx0 == 0 && (ActivePx1 >= ActivePx0 || ActivePx0 == 0)));
			const bool bStripHasNext = bUseCam1Strip && (VfxAov1Next.HdrColorPixels.Num() == TotalPx);
			for (int32 y = 0; y < SafeRes; ++y)
			{
				for (int32 x = 0; x < SafeRes; ++x)
				{
					const int32 Idx = y * SafeRes + x;
					if (bUseCam1Strip)
					{
						const FLinearColor C1 = VfxAov1.HdrColorPixels[Idx];
						const bool bC1Finite = FMath::IsFinite(C1.R) && FMath::IsFinite(C1.G) && FMath::IsFinite(C1.B);
						const FLinearColor C1N = bStripHasNext ? VfxAov1Next.HdrColorPixels[Idx] : C1;
						const bool bC1NFinite = !bStripHasNext || (FMath::IsFinite(C1N.R) && FMath::IsFinite(C1N.G) && FMath::IsFinite(C1N.B));
						const FLinearColor Bg1 = BgAov1.HdrColorPixels[Idx];
						const bool bBg1Finite = FMath::IsFinite(Bg1.R) && FMath::IsFinite(Bg1.G) && FMath::IsFinite(Bg1.B);
						const FLinearColor SafeBg1 = bBg1Finite ? Bg1 : FLinearColor::Black;
						const bool bNan = (!bC1Finite || !bC1NFinite) && bBg1Finite;
						Canvas[y * W + x] = bNan ? FColor(255, 0, 255, 255) : TonemapAcesToSrgb(bC1Finite ? C1 : FLinearColor::Black);
						const float Diff1Px = bC1Finite ? (FMath::Abs(C1.R - SafeBg1.R) + FMath::Abs(C1.G - SafeBg1.G) + FMath::Abs(C1.B - SafeBg1.B)) : 0.0f;
						const float Diff1NPx = (bStripHasNext && bC1NFinite) ? (FMath::Abs(C1N.R - SafeBg1.R) + FMath::Abs(C1N.G - SafeBg1.G) + FMath::Abs(C1N.B - SafeBg1.B)) : 0.0f;
						const float Diff = bNan ? 1.0f : FMath::Clamp(FMath::Max(Diff1Px, Diff1NPx) * 0.5f, 0.0f, 1.0f);
						Canvas[y * W + (SafeRes + x)] = bNan
							? FColor(255, 0, 255, 255)
							: FColor(static_cast<uint8>(Diff * 255.0f), static_cast<uint8>(Diff * 180.0f), static_cast<uint8>(Diff * 40.0f), 255);
					}
					else
					{
						const FLinearColor C0 = VfxAov0.HdrColorPixels.IsValidIndex(Idx) ? VfxAov0.HdrColorPixels[Idx] : FLinearColor::Black;
						const bool bC0Finite = FMath::IsFinite(C0.R) && FMath::IsFinite(C0.G) && FMath::IsFinite(C0.B);
						const bool bSameCam1 = !bReframedMidLife && VfxAov1.HdrColorPixels.IsValidIndex(Idx);
						const FLinearColor C1 = bSameCam1 ? VfxAov1.HdrColorPixels[Idx] : C0;
						const bool bC1Finite = !bSameCam1 || (FMath::IsFinite(C1.R) && FMath::IsFinite(C1.G) && FMath::IsFinite(C1.B));
						const FLinearColor Bg0 = BgAov.HdrColorPixels.IsValidIndex(Idx) ? BgAov.HdrColorPixels[Idx] : FLinearColor::Black;
						const bool bBg0Finite = FMath::IsFinite(Bg0.R) && FMath::IsFinite(Bg0.G) && FMath::IsFinite(Bg0.B);
						const FLinearColor SafeBg0 = bBg0Finite ? Bg0 : FLinearColor::Black;
						const bool bNan = (!bC0Finite || !bC1Finite) && bBg0Finite;
						Canvas[y * W + x] = bNan ? FColor(255, 0, 255, 255) : TonemapAcesToSrgb(bC0Finite ? C0 : FLinearColor::Black);
						const float Diff0Px = bC0Finite ? (FMath::Abs(C0.R - SafeBg0.R) + FMath::Abs(C0.G - SafeBg0.G) + FMath::Abs(C0.B - SafeBg0.B)) : 0.0f;
						const float Diff1Px = (bSameCam1 && bC1Finite) ? (FMath::Abs(C1.R - SafeBg0.R) + FMath::Abs(C1.G - SafeBg0.G) + FMath::Abs(C1.B - SafeBg0.B)) : 0.0f;
						const float Diff = bNan ? 1.0f : FMath::Clamp(FMath::Max(Diff0Px, Diff1Px) * 0.5f, 0.0f, 1.0f);
						Canvas[y * W + (SafeRes + x)] = bNan
							? FColor(255, 0, 255, 255)
							: FColor(static_cast<uint8>(Diff * 255.0f), static_cast<uint8>(Diff * 180.0f), static_cast<uint8>(Diff * 40.0f), 255);
					}
				}
			}
			const FColor FooterColor = Report.bPassed ? FColor(60, 225, 115, 255) : FColor(245, 75, 75, 255);
			DrawBitmapText(Canvas, W, H, TEXT("1: VFX HDR"), 8, 8, FColor(235, 240, 248, 255), 1);
			DrawBitmapText(Canvas, W, H, TEXT("2: DIFFERENTIAL MASK"), SafeRes + 8, 8, FColor(235, 240, 248, 255), 1);
			DrawBitmapText(
				Canvas, W, H,
				FString::Printf(TEXT("VFX OPTICS: %s | ACTIVE=%d PX"),
					Report.bPassed ? TEXT("PASS") : *Report.FailureCode,
					Report.DifferentialActivePixelCount),
				8, SafeRes + 8, FooterColor, 1);
			DrawBitmapText(
				Canvas, W, H,
				FString::Printf(TEXT("PEAK=%.1f | BOUNDS=%.1fCM | NAN=%d"),
					Report.PeakHdrLuminance, Report.BoundsSpanCm, Report.NanOrInfPixelCount),
				8, SafeRes + 24, FooterColor, 1);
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
