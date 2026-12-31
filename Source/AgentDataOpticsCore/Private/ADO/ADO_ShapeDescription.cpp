// Copyright 2026 Solarian Industries LLC. All Rights Reserved.

#include "ADO/ADO_ShapeDescription.h"

#if ADO_WITH_MORPHOLOGY_OPTICS

#include "ADO/ADO_OpticsShared.h"
#include "ADO/ADO_RhiGuards.h"
#include "ADO/ADO_ShapeDescriptionMath.h"

#include "Animation/MorphTarget.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Actor.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace ADO_NS
{
	namespace ShapeDescriptionInternal
	{
		/** Names in "A:0.5+B, C"; empty parts and Base/None are left out. */
		static TArray<FName> MorphNames(const FString& Tiers)
		{
			TArray<FString> Parts;
			Tiers.Replace(TEXT(","), TEXT("+")).ParseIntoArray(Parts, TEXT("+"), true);
			TArray<FName> Names;
			for (const FString& Part : Parts)
			{
				FString Name = Part, Weight;
				Part.Split(TEXT(":"), &Name, &Weight);
				Name.TrimStartAndEndInline();
				if (!Name.IsEmpty() && !Name.Equals(TEXT("Base"), ESearchCase::IgnoreCase) && !Name.Equals(TEXT("None"), ESearchCase::IgnoreCase)) Names.AddUnique(FName(*Name));
			}
			return Names;
		}

		static USkeletalMesh* ResolveMesh(UObject* Target, const TArray<FName>& Wanted)
		{
			if (!IsValid(Target)) return nullptr;
			if (USkeletalMesh* Mesh = Cast<USkeletalMesh>(Target)) return Mesh;
			if (const USkeletalMeshComponent* Comp = Cast<USkeletalMeshComponent>(Target)) return Comp->GetSkeletalMeshAsset();
			if (const AActor* Actor = Cast<AActor>(Target))
			{
				// The mesh that has the named morphs; a face usually has more morphs than the body, so their number only breaks ties
				USkeletalMesh* Best = nullptr;
				int32 BestFound = -1;
				TInlineComponentArray<USkeletalMeshComponent*> Comps(Actor);
				for (const USkeletalMeshComponent* Comp : Comps)
				{
					USkeletalMesh* Mesh = IsValid(Comp) ? Comp->GetSkeletalMeshAsset() : nullptr;
					if (!Mesh) continue;
					int32 Found = 0;
					for (const FName& Name : Wanted) Found += Mesh->FindMorphTarget(Name) != nullptr;
					if (Found > BestFound || (Found == BestFound && Mesh->GetMorphTargets().Num() > Best->GetMorphTargets().Num())) { Best = Mesh; BestFound = Found; }
				}
				return Best;
			}
			return nullptr;
		}

		/** Same triangles between the same vertex numbers, in any order: only then do two meshes match point by point. */
		static bool SameTriangles(const TArray<uint32>& A, const TArray<uint32>& B)
		{
			if (A.Num() != B.Num()) return false;
			if (A == B) return true;
			const auto Sorted = [](const TArray<uint32>& In)
			{
				TArray<FIntVector> Out;
				Out.Reserve(In.Num() / 3);
				for (int32 I = 0; I + 2 < In.Num(); I += 3)
				{
					FIntVector T(static_cast<int32>(In[I]), static_cast<int32>(In[I + 1]), static_cast<int32>(In[I + 2]));
					while (T.X > T.Y || T.X > T.Z) T = FIntVector(T.Y, T.Z, T.X);
					Out.Add(T);
				}
				Out.Sort([](const FIntVector& L, const FIntVector& R) { return L.X != R.X ? L.X < R.X : L.Y != R.Y ? L.Y < R.Y : L.Z < R.Z; });
				return Out;
			};
			return Sorted(A) == Sorted(B);
		}

		static bool ReadRestPose(const USkeletalMesh* Mesh, int32 Lod, TArray<FVector3f>& OutPositions, TArray<uint32>& OutIndices, TArray<FVector3f>* OutNormals = nullptr)
		{
			const FSkeletalMeshRenderData* RenderData = Mesh ? Mesh->GetResourceForRendering() : nullptr;
			if (!RenderData || !RenderData->LODRenderData.IsValidIndex(Lod)) return false;
			const FSkeletalMeshLODRenderData& LodData = RenderData->LODRenderData[Lod];
			const FPositionVertexBuffer& Buffer = LodData.StaticVertexBuffers.PositionVertexBuffer;
			if (Buffer.GetNumVertices() == 0 || !Buffer.GetVertexData()) return false;
			OutPositions.SetNumUninitialized(static_cast<int32>(Buffer.GetNumVertices()));
			for (int32 V = 0; V < OutPositions.Num(); ++V) OutPositions[V] = Buffer.VertexPosition(static_cast<uint32>(V));
			if (!IsMultiSizeIndexContainerCPUAccessible(LodData.MultiSizeIndexContainer)) return false;
			LodData.MultiSizeIndexContainer.GetIndexBuffer(OutIndices);
			if (OutIndices.Num() < 3) return false;
			const FStaticMeshVertexBuffer& Tangents = LodData.StaticVertexBuffers.StaticMeshVertexBuffer;
			if (OutNormals && Tangents.GetNumVertices() == Buffer.GetNumVertices() && Tangents.GetTangentData())
			{
				OutNormals->SetNumUninitialized(OutPositions.Num());
				for (int32 V = 0; V < OutPositions.Num(); ++V) { const FVector4f N = Tangents.VertexTangentZ(static_cast<uint32>(V)); (*OutNormals)[V] = FVector3f(N.X, N.Y, N.Z); }
			}
			return true;
		}

		/** Adds "A:0.5+B" to the positions. False when a named morph does not exist, has no data at this LOD, or has an unreadable weight. */
		static bool AddMorphs(const USkeletalMesh* Mesh, int32 Lod, const FString& Spec, TArray<FVector3f>& InOutPositions, FString& OutError)
		{
			TArray<FString> Parts;
			Spec.ParseIntoArray(Parts, TEXT("+"), true);
			for (FString Part : Parts)
			{
				FString Name = Part, WeightText;
				float Weight = 1.0f;
				const bool bWeighted = Part.Split(TEXT(":"), &Name, &WeightText);
				Name.TrimStartAndEndInline();
				WeightText.TrimStartAndEndInline();
				if (Name.IsEmpty() || Name.Equals(TEXT("Base"), ESearchCase::IgnoreCase) || Name.Equals(TEXT("None"), ESearchCase::IgnoreCase)) continue;
				const UMorphTarget* Morph = Mesh->FindMorphTarget(FName(*Name));
				if (!Morph)
				{
					OutError = FString::Printf(TEXT("%s has no morph target named %s"), *Mesh->GetName(), *Name);
					return false;
				}
				if (bWeighted)
				{
					if (WeightText.IsNumeric()) Weight = FCString::Atof(*WeightText);
					if (!WeightText.IsNumeric() || !FMath::IsFinite(Weight))
					{
						OutError = FString::Printf(TEXT("the weight '%s' of %s is not a number"), *WeightText, *Name);
						return false;
					}
				}
				if (!Morph->HasDataForLOD(Lod))
				{
					OutError = FString::Printf(TEXT("morph target %s of %s has no data at LOD %d"), *Name, *Mesh->GetName(), Lod);
					return false;
				}
				for (FMorphTargetDeltaIterator It = Morph->GetDeltaIteratorForLOD(Lod); !It.AtEnd(); ++It)
				{
					const FMorphTargetDelta& Delta = *It;
					if (InOutPositions.IsValidIndex(static_cast<int32>(Delta.SourceIdx))) InOutPositions[Delta.SourceIdx] += Delta.PositionDelta * Weight;
				}
			}
			return true;
		}

		/** Component axes closest to the character's left, forward and up, so level cuts stay level in the rest pose. */
		static void PickAxes(USkeletalMesh* Mesh, FVector& OutLeft, FVector& OutForward, FVector& OutUp)
		{
			OutLeft = FVector::ForwardVector;
			OutForward = FVector::RightVector;
			OutUp = FVector::UpVector;
			USkeletalMeshComponent* Comp = NewObject<USkeletalMeshComponent>(GetTransientPackage(), NAME_None, RF_Transient);
			Comp->SetSkeletalMesh(Mesh);
			const FIntrinsicCharacterFrame Frame = DeriveIntrinsicCharacterFrame(Comp, /*bAllowRefPoseFallback=*/true);
			Comp->MarkAsGarbage();
			if (!Frame.bDerivedFromSkeleton) return;
			const auto Snap = [](const FVector& V)
			{
				const FVector A = V.GetAbs();
				return A.X >= A.Y && A.X >= A.Z ? FVector(FMath::Sign(V.X), 0, 0) : A.Y >= A.Z ? FVector(0, FMath::Sign(V.Y), 0) : FVector(0, 0, FMath::Sign(V.Z));
			};
			const FVector Up = Snap(Frame.UpAxis), Forward = Snap(Frame.FwdAxis);
			if (FMath::Abs(FVector::DotProduct(Up, Forward)) > 0.5) return;
			OutUp = Up;
			OutForward = Forward;
			OutLeft = FVector::CrossProduct(Forward, Up);
		}

		static bool FindMarkers(const USkeletalMesh* Mesh, const FString& Text, const TArray<FVector3f>& Surface, std::vector<int>& Out, FString& OutError)
		{
			TArray<FString> Items;
			Text.ParseIntoArray(Items, TEXT(";"), true);
			for (FString Item : Items)
			{
				Item.TrimStartAndEndInline();
				if (Item.IsEmpty()) continue;
				TArray<FString> Numbers;
				Item.ParseIntoArrayWS(Numbers, TEXT(","), true);
				FVector Point;
				if (Numbers.Num() == 3 && Numbers[0].IsNumeric() && Numbers[1].IsNumeric() && Numbers[2].IsNumeric())
				{
					Point = FVector(FCString::Atod(*Numbers[0]), FCString::Atod(*Numbers[1]), FCString::Atod(*Numbers[2]));
				}
				else
				{
					const FReferenceSkeleton& Skeleton = Mesh->GetRefSkeleton();
					int32 Bone = Skeleton.FindBoneIndex(FName(*Item));
					if (Bone == INDEX_NONE)
					{
						OutError = FString::Printf(TEXT("marker '%s' is neither three numbers nor a bone of %s"), *Item, *Mesh->GetName());
						return false;
					}
					FTransform Pose = FTransform::Identity;
					for (; Bone != INDEX_NONE; Bone = Skeleton.GetParentIndex(Bone)) Pose = Pose * Skeleton.GetRefBonePose()[Bone];
					Point = Pose.GetLocation();
				}
				int32 Nearest = INDEX_NONE;
				double Best = TNumericLimits<double>::Max();
				for (int32 V = 0; V < Surface.Num(); ++V)
				{
					const double D = FVector::DistSquared(FVector(Surface[V]), Point);
					if (D < Best) { Best = D; Nearest = V; }
				}
				if (Nearest == INDEX_NONE) return false;
				Out.push_back(Nearest);
			}
			return true;
		}

		static FString ToF(const std::string& S) { return FString(UTF8_TO_TCHAR(S.c_str())); }

		static FString NoteCode(const std::string& Code)
		{
			static const TCHAR* const Known[] = {
				TEXT("SHAPE_EDGE_OUTLINE"), TEXT("SHAPE_INNER_LEDGE"), TEXT("SHAPE_MARKER_OFF_TOP"), TEXT("SHAPE_MASS_OFF_MARKER"), TEXT("SHAPE_SECOND_CORNER"),
				TEXT("SHAPE_RIDGE"), TEXT("SHAPE_HOLLOW"), TEXT("SHAPE_LOCAL_BUMP"), TEXT("SHAPE_STRAIGHT_EDGE"), TEXT("SHAPE_SECOND_LEVEL"), TEXT("SHAPE_TALL"), TEXT("SHAPE_SHARP_BEND"), TEXT("SHAPE_BRIDGE"), TEXT("SHAPE_FOLD_WRAP"), TEXT("SHAPE_SHARP_CREASE"), TEXT("SHAPE_FOLDED_SKIN"), TEXT("SHAPE_GROWTH_OUT_OF_ORDER")};
			const FString Wanted = ToF(Code);
			for (const TCHAR* K : Known) if (Wanted == K) return K;
			return Wanted;
		}
	}

	FShapeDescriptionReport DescribeMorphShape(UObject* TargetMeshOrComponent, const FShapeDescriptionConfig& Config)
	{
		using namespace ShapeDescriptionInternal;
		FShapeDescriptionReport Report;
		const auto Fail = [&Report](const TCHAR* Code, const FString& Why)
		{
			Report.FailureCode = Code;
			Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — ShapeDescription] Failed (%s): %s"), Code, *Why);
			return Report;
		};

		const TArray<FName> Wanted = MorphNames(Config.OrderedMorphTiersCsv);
		USkeletalMesh* Mesh = ResolveMesh(TargetMeshOrComponent, Wanted);
		if (!Mesh) return Fail(TEXT("SHAPE_INVALID_TARGET"), TEXT("no skeletal mesh found on the target."));
		Report.TargetName = Mesh->GetName();
		TArray<FString> Tiers;
		Config.OrderedMorphTiersCsv.ParseIntoArray(Tiers, TEXT(","), true);
		for (FString& Tier : Tiers) Tier.TrimStartAndEndInline();
		Tiers.RemoveAll([](const FString& Tier) { return Tier.IsEmpty(); });
		if (Tiers.IsEmpty()) return Fail(TEXT("SHAPE_NO_TIERS"), TEXT("name at least one morph target, in growth order."));

		const int32 Lod = FMath::Max(Config.ActiveLOD, 0);
		TArray<FVector3f> Rest, RestNormals;
		TArray<uint32> Indices, OtherIndices;
		if (!ReadRestPose(Mesh, Lod, Rest, Indices, &RestNormals)) return Fail(TEXT("SHAPE_INVALID_TARGET"), TEXT("the mesh data of this LOD cannot be read on the CPU."));
		USkeletalMesh* ReferenceMesh = Config.OptionalReferenceMesh ? ResolveMesh(Config.OptionalReferenceMesh, Config.ReferenceMorph.IsEmpty() ? Wanted : MorphNames(Config.ReferenceMorph)) : Mesh;
		TArray<FVector3f> Reference;
		if (!ReferenceMesh || !ReadRestPose(ReferenceMesh, Lod, Reference, OtherIndices)) return Fail(TEXT("SHAPE_INVALID_TARGET"), TEXT("the reference mesh cannot be read."));
		if (Reference.Num() != Rest.Num()) return Fail(TEXT("SHAPE_TOPOLOGY_MISMATCH"), FString::Printf(TEXT("the reference mesh has %d vertices, the target %d."), Reference.Num(), Rest.Num()));
		if (!SameTriangles(Indices, OtherIndices)) return Fail(TEXT("SHAPE_TOPOLOGY_MISMATCH"), TEXT("the reference mesh has the same number of vertices but different triangles, so its points cannot be matched."));
		FString Error;
		if (!AddMorphs(ReferenceMesh, Lod, Config.ReferenceMorph, Reference, Error)) return Fail(TEXT("SHAPE_NO_TIERS"), Error);

		FVector Left, Forward, Up;
		PickAxes(Mesh, Left, Forward, Up);
		const auto Convert = [&](const TArray<FVector3f>& In)
		{
			ShapeDescription::FPositions Out(static_cast<size_t>(In.Num()));
			for (int32 V = 0; V < In.Num(); ++V)
			{
				const FVector P(In[V]);
				Out[V] = ShapeDescription::FVec3(FVector::DotProduct(P, Left), FVector::DotProduct(P, Forward), FVector::DotProduct(P, Up));
			}
			return Out;
		};

		ShapeDescription::FInput Input;
		Input.Reference = Convert(Reference);
		if (RestNormals.Num() == Rest.Num()) Input.Normals = Convert(RestNormals);
		for (int32 I = 0; I + 2 < Indices.Num(); I += 3) Input.Tris.push_back({static_cast<int>(Indices[I]), static_cast<int>(Indices[I + 1]), static_cast<int>(Indices[I + 2])});
		if (!FindMarkers(Mesh, Config.MarkerPoints, Rest, Input.Markers, Error)) return Fail(TEXT("SHAPE_MARKER_NOT_FOUND"), Error);

		const auto Describe = [&](const USkeletalMesh* From, const TArray<FVector3f>& FromRest, ShapeDescription::FResult& Out)
		{
			Input.Tiers.clear();
			for (const FString& Tier : Tiers)
			{
				TArray<FVector3f> Positions = FromRest;
				if (!AddMorphs(From, Lod, Tier, Positions, Error)) return false;
				Input.Tiers.push_back({std::string(TCHAR_TO_UTF8(*Tier)), Convert(Positions)});
			}
			Out = ShapeDescription::DescribeShape(Input);
			return true;
		};
		ShapeDescription::FResult Result;
		if (!Describe(Mesh, Rest, Result)) return Fail(TEXT("SHAPE_NO_TIERS"), Error);
		if (!Result.bValid) return Fail(TEXT("SHAPE_NOTHING_MOVES"), ToF(Result.Error));

		if (Config.OptionalEarlierMesh)
		{
			const USkeletalMesh* Earlier = ResolveMesh(Config.OptionalEarlierMesh, Wanted);
			TArray<FVector3f> EarlierRest;
			if (!Earlier || !ReadRestPose(Earlier, Lod, EarlierRest, OtherIndices)) return Fail(TEXT("SHAPE_INVALID_TARGET"), TEXT("the earlier mesh cannot be read."));
			if (EarlierRest.Num() != Rest.Num()) return Fail(TEXT("SHAPE_TOPOLOGY_MISMATCH"), FString::Printf(TEXT("the earlier mesh has %d vertices, the target %d."), EarlierRest.Num(), Rest.Num()));
			if (!SameTriangles(Indices, OtherIndices)) return Fail(TEXT("SHAPE_TOPOLOGY_MISMATCH"), TEXT("the earlier mesh has the same number of vertices but different triangles, so its points cannot be matched."));
			ShapeDescription::FResult Before;
			if (!Describe(Earlier, EarlierRest, Before)) return Fail(TEXT("SHAPE_NO_TIERS"), Error);
			if (Before.bValid) for (const std::string& Line : ShapeDescription::CompareShapes(Result, Before)) Report.ChangesFromEarlier.Add(ToF(Line));
		}

		TArray<FString> Lines;
		if (!Result.Frame.empty()) Lines.Add(ToF(Result.Frame));
		TArray<TSharedPtr<FJsonValue>> JsonRegions, JsonNotes;
		for (const ShapeDescription::FTierResult& Tier : Result.Tiers)
		{
			Lines.Add(FString::Printf(TEXT("== %s"), *ToF(Tier.Name)));
			size_t Next = 0;
			for (const ShapeDescription::FRegion& G : Tier.Regions)
			{
				FShapeRegionSample S;
				S.TierLabel = ToF(Tier.Name);
				S.Side = ToF(G.Side);
				S.VolumeMl = static_cast<float>(G.VolumeMl);
				S.DepthCm = static_cast<float>(G.DepthCm);
				S.InnerReachCm = static_cast<float>(G.InnerCm);
				S.OuterReachCm = static_cast<float>(G.OuterCm);
				S.UpperReachCm = static_cast<float>(G.UpperCm);
				S.LowerReachCm = static_cast<float>(G.LowerCm);
				S.OuterVolumeShare = static_cast<float>(G.OuterShare);
				S.UpperVolumeShare = static_cast<float>(G.UpperShare);
				S.FacingOutwardDeg = static_cast<float>(G.FacingOutDeg);
				S.TopOffsetOutCm = static_cast<float>(G.TopOutCm);
				S.TopOffsetUpCm = static_cast<float>(G.TopUpCm);
				S.FrontHalfOffsetOutCm = static_cast<float>(G.MassOutCm);
				S.FrontHalfOffsetUpCm = static_cast<float>(G.MassUpCm);
				S.LowerFoldDeg = static_cast<float>(G.FoldDeg);
				S.HangCm = static_cast<float>(G.HangCm);
				S.RaisedHeightCm = static_cast<float>(G.RaisedHighCm);
				S.RaisedWidthCm = static_cast<float>(G.RaisedWideCm);
				S.SharpBendDeg = static_cast<float>(G.SharpBendDeg);
				S.CreaseDeg = static_cast<float>(G.CreaseDeg);
				S.FoldedFaces = G.FoldedFaces;
				S.bHasFold = G.bHasFoldEnds;
				S.FoldInnerEndCm = static_cast<float>(G.FoldInnerCm);
				S.FoldOuterEndCm = static_cast<float>(G.FoldOuterCm);
				S.FoldInnerDropCm = static_cast<float>(G.FoldInnerDropCm);
				S.ChannelDepthCm = static_cast<float>(G.ChannelDeepCm);
				S.ChannelGapMm = static_cast<float>(G.ChannelGapMm);
				S.bHasBridge = G.bHasBridge;
				S.BridgeCm = static_cast<float>(G.BridgeCm);
				S.EdgeSlopeDeg = static_cast<float>(G.EdgeSlopeDeg);
				S.InnerLedgeShare = static_cast<float>(G.LedgeShare);
				for (const size_t End = Next + G.SentenceCount; Next < End && Next < Tier.Sentences.size(); ++Next)
				{
					S.Sentences.Add(ToF(Tier.Sentences[Next]));
					Lines.Add(S.Sentences.Last());
				}
				const TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
				J->SetStringField(TEXT("tier"), S.TierLabel);
				J->SetStringField(TEXT("side"), S.Side);
				const TPair<const TCHAR*, float> Fields[] = {
					{TEXT("volume_ml"), S.VolumeMl}, {TEXT("depth_cm"), S.DepthCm}, {TEXT("inner_reach_cm"), S.InnerReachCm}, {TEXT("outer_reach_cm"), S.OuterReachCm},
					{TEXT("upper_reach_cm"), S.UpperReachCm}, {TEXT("lower_reach_cm"), S.LowerReachCm}, {TEXT("outer_volume_share"), S.OuterVolumeShare}, {TEXT("upper_volume_share"), S.UpperVolumeShare},
					{TEXT("facing_outward_deg"), S.FacingOutwardDeg}, {TEXT("top_offset_out_cm"), S.TopOffsetOutCm}, {TEXT("top_offset_up_cm"), S.TopOffsetUpCm},
					{TEXT("front_half_offset_out_cm"), S.FrontHalfOffsetOutCm}, {TEXT("front_half_offset_up_cm"), S.FrontHalfOffsetUpCm}, {TEXT("lower_fold_deg"), S.LowerFoldDeg}, {TEXT("hang_cm"), S.HangCm}, {TEXT("raised_height_cm"), S.RaisedHeightCm}, {TEXT("raised_width_cm"), S.RaisedWidthCm}, {TEXT("sharp_bend_deg"), S.SharpBendDeg}, {TEXT("crease_deg"), S.CreaseDeg}, {TEXT("folded_faces"), static_cast<float>(S.FoldedFaces)},
					{TEXT("edge_slope_deg"), S.EdgeSlopeDeg}, {TEXT("inner_ledge_share"), S.InnerLedgeShare}};
				for (const TPair<const TCHAR*, float>& Field : Fields) J->SetNumberField(Field.Key, Field.Value);
				// left out where there is no fold or no pair to measure
				if (S.bHasFold)
				{
					J->SetNumberField(TEXT("fold_inner_end_cm"), S.FoldInnerEndCm);
					J->SetNumberField(TEXT("fold_outer_end_cm"), S.FoldOuterEndCm);
					J->SetNumberField(TEXT("fold_inner_drop_cm"), S.FoldInnerDropCm);
					J->SetNumberField(TEXT("channel_depth_cm"), S.ChannelDepthCm);
					J->SetNumberField(TEXT("channel_gap_mm"), S.ChannelGapMm);
				}
				if (S.bHasBridge) J->SetNumberField(TEXT("bridge_cm"), S.BridgeCm);
				JsonRegions.Add(MakeShared<FJsonValueObject>(J));
				Report.Regions.Add(MoveTemp(S));
			}
		}
		for (const std::string& Line : Result.Growth) Report.Growth.Add(ToF(Line));
		for (const ShapeDescription::FNote& Note : Result.Notes)
		{
			Report.Notes.Add({NoteCode(Note.Code), ToF(Note.Tier), ToF(Note.Side), ToF(Note.Text)});
			const TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
			J->SetStringField(TEXT("code"), Report.Notes.Last().Code);
			J->SetStringField(TEXT("tier"), Report.Notes.Last().TierLabel);
			J->SetStringField(TEXT("side"), Report.Notes.Last().Side);
			J->SetStringField(TEXT("text"), Report.Notes.Last().Text);
			JsonNotes.Add(MakeShared<FJsonValueObject>(J));
		}
		if (Report.Growth.Num() > 0) { Lines.Add(TEXT("== Growth")); Lines.Append(Report.Growth); }
		if (Report.ChangesFromEarlier.Num() > 0) { Lines.Add(TEXT("== Changes from the earlier version")); Lines.Append(Report.ChangesFromEarlier); }
		Lines.Add(TEXT("== Look here"));
		if (Report.Notes.IsEmpty()) Lines.Add(TEXT("Nothing stands out."));
		for (const FShapeNote& Note : Report.Notes) Lines.Add(FString::Printf(TEXT("%s, %s, %s: %s."), *Note.TierLabel, *Note.Side, *Note.Code, *Note.Text));
		Report.Description = FString::Join(Lines, TEXT("\n"));

		const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("target"), Report.TargetName);
		Root->SetArrayField(TEXT("regions"), JsonRegions);
		Root->SetArrayField(TEXT("notes"), JsonNotes);
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Report.SummaryJson);
		FJsonSerializer::Serialize(Root, Writer);

		Report.bPassed = true;
		Report.SummaryLog = FString::Printf(TEXT("[AgentDataOptics — ShapeDescription] %s: %d sizes measured, %d notes on where to look."), *Report.TargetName, Tiers.Num(), Report.Notes.Num());
		return Report;
	}
}

#endif // ADO_WITH_MORPHOLOGY_OPTICS
