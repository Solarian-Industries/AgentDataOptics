// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Describes shapes from a plain text file, with the same code the lens uses and no engine.
//   g++ -std=c++17 -O2 -I Source/AgentDataOpticsCore/Public tools/shape_description/describe_shape.cpp -o describe_shape
//   cl /std:c++17 /O2 /EHsc /I Source\AgentDataOpticsCore\Public tools\shape_description\describe_shape.cpp
// File: "vertices N", N lines "x y z [skip]" (reference, cm; X = left, Y = forward, Z = up; skip = 1 leaves a vertex out),
//   "triangles M", M lines "a b c", "markers K i j ...", then for each size "tier NAME" and N lines "x y z".
// Usage: describe_shape <file> [--notes | --numbers | --outlines | --lines] [marker relief radius in cm]
#define ADO_NS AdoShapeCli
#include "ADO/ADO_ShapeDescriptionMath.h"
#include <cstring>
#include <fstream>
#include <iostream>
using namespace ADO_NS::ShapeDescription;

int main(int Argc, char** Argv)
{
	if (Argc < 2) { std::fprintf(stderr, "usage: describe_shape <file> [--notes | --numbers | --outlines | --lines | --edge | --underside | --fold] [marker radius]\n"); return 2; }
	std::ifstream F(Argv[1]); FInput In; std::string Word; size_t N = 0;
	while (F >> Word)
	{
		if (Word == "vertices") { F >> N; std::string Line; std::getline(F, Line); for (size_t i = 0; i < N && std::getline(F, Line); ++i) { FVec3 P; int Skip = 0; std::sscanf(Line.c_str(), "%lf %lf %lf %d", &P.X, &P.Y, &P.Z, &Skip); In.Reference.push_back(P); In.Excluded.push_back(Skip != 0); } }
		else if (Word == "triangles") { size_t M; F >> M; In.Tris.resize(M); for (FTri& t : In.Tris) F >> t[0] >> t[1] >> t[2]; }
		else if (Word == "markers") { size_t K; F >> K; In.Markers.resize(K); for (int& m : In.Markers) F >> m; }
		else if (Word == "tier") { FTier T; F >> T.Name; T.P.resize(N); for (FVec3& P : T.P) F >> P.X >> P.Y >> P.Z; In.Tiers.push_back(std::move(T)); }
		else { std::fprintf(stderr, "unexpected word: %s\n", Word.c_str()); return 2; }
	}
	if (Argc > 3) In.MarkerRadiusCm = std::atof(Argv[3]);
	const FResult R = DescribeShape(In); if (!R.bValid) { std::fprintf(stderr, "%s\n", R.Error.c_str()); return 1; }
	const bool bNotes = Argc > 2 && !std::strcmp(Argv[2], "--notes"), bNumbers = Argc > 2 && !std::strcmp(Argv[2], "--numbers");
	if (bNumbers)
	{
		std::printf("tier,side,move,sink,volume,outer_share,upper_share,depth,inner,outer,upper,lower,facing_out,marker_out,top_out,top_up,mass_out,mass_up,far_out,far_up,fold_deg,fold_down,edge_slope,edge_step,ledge_deg,ledge_share,second_corner,second_at,ridge_max,ridge_mean,ridge_at,hollow,worst_departure,hang,raised_high,raised_wide,raised_across,sharp_bend,sharp_out,sharp_up,bridge,fold_mid,fold_inner,fold_inner_drop,fold_outer,channel_depth,channel_gap,crease,crease_out,crease_up,folded_faces,folded_out,folded_up\n");
		for (const FTierResult& T : R.Tiers) for (const FRegion& G : T.Regions)
		{
			double Sc = 0, ScAt = 0, Rm = 0, Rn = 0, Ra = 0, Ho = 0, De = 0;
			for (const FSection& O : G.Sections) { if (O.bLevel && O.SecondCorner > Sc) { Sc = O.SecondCorner; ScAt = O.SecondCornerAtCm; } if (O.bLevel && std::fabs(O.MaxBendAtCm) < 2 && O.MaxBend > Rm) { Rm = O.MaxBend; Rn = O.MeanBend; Ra = O.AtCm; } Ho = std::max(Ho, O.HollowMm); }
			for (const FDeparture& D : G.Departures) if (!D.bLowerEdge && std::fabs(D.Mm) > std::fabs(De)) De = D.Mm;
			std::printf("%s,%s", T.Name.c_str(), G.Side.c_str());
			for (double V : {G.MoveCm, G.SinkCm, G.VolumeMl, G.OuterShare, G.UpperShare, G.DepthCm, G.InnerCm, G.OuterCm, G.UpperCm, G.LowerCm, G.FacingOutDeg, G.MarkerOutDeg, G.TopOutCm, G.TopUpCm, G.MassOutCm, G.MassUpCm, G.FarOutCm, G.FarUpCm, G.FoldDeg, G.FoldDownCm, G.EdgeSlopeDeg, G.EdgeStepMm, G.LedgeDeg, G.LedgeShare, Sc, ScAt, Rm, Rn, Ra, Ho, De, G.HangCm, G.RaisedHighCm, G.RaisedWideCm, G.RaisedAcrossCm, G.SharpBendDeg, G.SharpBendOutCm, G.SharpBendUpCm}) std::printf(",%.2f", V);
			// left empty where there is no pair or no fold to measure
			if (G.bHasBridge) std::printf(",%.2f", G.BridgeCm); else std::printf(",");
			if (G.bHasFoldEnds) std::printf(",%.2f,%.2f,%.2f,%.2f,%.2f,%.1f", G.FoldMidCm, G.FoldInnerCm, G.FoldInnerDropCm, G.FoldOuterCm, G.ChannelDeepCm, G.ChannelGapMm); else std::printf(",,,,,,");
			std::printf(",%.2f,%.2f,%.2f,%d,%.2f,%.2f\n", G.CreaseDeg, G.CreaseOutCm, G.CreaseUpCm, G.FoldedFaces, G.FoldedOutCm, G.FoldedUpCm);
		}
		return 0;
	}
	if (Argc > 2 && !std::strcmp(Argv[2], "--lines"))
	{
		std::printf("tier,side,kind,length,share,off,from_out,from_up,to_out,to_up,bend,wide\n");
		for (const FTierResult& T : R.Tiers) for (const FRegion& G : T.Regions) for (const FLine& L : G.Lines)
			std::printf("%s,%s,%s,%.1f,%.2f,%.2f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f\n", T.Name.c_str(), G.Side.c_str(), L.Kind, L.LengthCm, L.Share, L.OffCm, L.FromOutCm, L.FromUpCm, L.ToOutCm, L.ToUpCm, L.BendDegPerCm, L.WideCm);
		return 0;
	}
	if (Argc > 2 && !std::strcmp(Argv[2], "--underside"))
	{
		std::printf("tier,side,second_level_share,up_cm,to_fold_cm\n");
		for (const FTierResult& T : R.Tiers) for (const FRegion& G : T.Regions) std::printf("%s,%s,%.2f,%.1f,%.1f\n", T.Name.c_str(), G.Side.c_str(), G.TerraceShare, G.TerraceUpCm, G.TerraceFoldCm);
		return 0;
	}
	if (Argc > 2 && !std::strcmp(Argv[2], "--fold"))
	{
		std::printf("tier,side,along,up,channel_depth,channel_gap\n");
		for (const FTierResult& T : R.Tiers) for (const FRegion& G : T.Regions) for (const FFoldCut& O : G.FoldLine) std::printf("%s,%s,%.2f,%.2f,%.2f,%.1f\n", T.Name.c_str(), G.Side.c_str(), O.AlongCm, O.UpCm, O.DepthCm, O.GapMm);
		return 0;
	}
	if (Argc > 2 && !std::strcmp(Argv[2], "--edge"))
	{
		std::printf("tier,side,edge_cm,straight_share,turn_deg,corner_out,corner_up\n");
		for (const FTierResult& T : R.Tiers) for (const FRegion& G : T.Regions) std::printf("%s,%s,%.1f,%.2f,%.0f,%.1f,%.1f\n", T.Name.c_str(), G.Side.c_str(), G.SeenEdgeCm, G.SeenStraight, G.SeenTurnDeg, G.SeenCornerOutCm, G.SeenCornerUpCm);
		return 0;
	}
	if (Argc > 2 && !std::strcmp(Argv[2], "--outlines"))
	{
		std::printf("tier,side,cut,at,length,bulges,flat,second,second_at,max,max_at,max_wide,mean,hollow,hollow_at\n");
		for (const FTierResult& T : R.Tiers) for (const FRegion& G : T.Regions) for (const FSection& O : G.Sections)
			std::printf("%s,%s,%s,%.1f,%.1f,%d,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f\n", T.Name.c_str(), G.Side.c_str(), O.bLevel ? "level" : "upright", O.AtCm, O.LengthCm, O.Bulges, O.FlatCm, O.SecondCorner, O.SecondCornerAtCm, O.MaxBend, O.MaxBendAtCm, O.MaxBendWideCm, O.MeanBend, O.HollowMm, O.HollowAtCm);
		return 0;
	}
	if (!R.Frame.empty()) std::printf("%s\n", R.Frame.c_str());
	if (!bNotes) { for (const FTierResult& T : R.Tiers) { std::printf("== %s\n", T.Name.c_str()); for (const auto& S : T.Sentences) std::printf("%s\n", S.c_str()); } std::printf("== Growth\n"); for (const auto& S : R.Growth) std::printf("%s\n", S.c_str()); }
	std::printf("== Look here\n"); for (const FNote& X : R.Notes) std::printf("%s, %s, %s: %s\n", X.Tier.c_str(), X.Side.c_str(), X.Code.c_str(), X.Text.c_str());
	return 0;
}
