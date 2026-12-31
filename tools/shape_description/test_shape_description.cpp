// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Planted-fault test for ADO_ShapeDescriptionMath.h. No engine needed:
//   g++ -std=c++17 -O2 -I Source/AgentDataOpticsCore/Public tools/shape_description/test_shape_description.cpp -o /tmp/t && /tmp/t
#define ADO_NS AdoShapeTest
#include "ADO/ADO_ShapeDescriptionMath.h"
#include <cstring>
#include <set>
using namespace ADO_NS::ShapeDescription;

struct FCase { const char* Name; std::function<double(double, double)> H; std::set<std::string> Want, Never; double Spacing = 0.5; };

// A curved wall, 40 cm wide and 36 cm high; U runs along the curve from the midline, Z up. Domes are planted at U = +-10, Z = 0.
static FVec3 Wall(double U, double Z) { const double R = 16; return {R * std::sin(U / R), R * std::cos(U / R), Z}; }
static double Sq(double X) { return X * X; }
static double Dome(double U, double Z, double A, double B, double D) { const double R = Sq(U / A) + Sq(Z / B); return R < 1 ? D * (1 - R) * Sq(1 - R) * (1 + 1.5 * R) : 0; }

int main(int Argc, char**)
{
	const bool bVerbose = Argc > 1; int Bad = 0;
	const std::set<std::string> All = {"SHAPE_EDGE_OUTLINE", "SHAPE_INNER_LEDGE", "SHAPE_MARKER_OFF_TOP", "SHAPE_MASS_OFF_MARKER", "SHAPE_SECOND_CORNER", "SHAPE_RIDGE", "SHAPE_HOLLOW", "SHAPE_LOCAL_BUMP", "SHAPE_STRAIGHT_EDGE", "SHAPE_SECOND_LEVEL", "SHAPE_TALL", "SHAPE_SHARP_BEND", "SHAPE_BRIDGE", "SHAPE_FOLD_WRAP", "SHAPE_SHARP_CREASE", "SHAPE_FOLDED_SKIN"};
	const std::set<std::string> Joins = {"SHAPE_SHARP_BEND", "SHAPE_BRIDGE", "SHAPE_FOLD_WRAP"};
	const auto Clean = [](double D) { return [D](double U, double Z) { return Dome(U, Z, 9.5, 9.5, D); }; };
	// a form that rises steeply from a lower edge at height Edge(V), V = distance outward from the marker
	const auto Shelf = [](double V, double Z, double Edge) { const double Up = Z - Edge; return Up > 0 ? 5 * (1 - std::exp(-Up / 1.5)) * Detail::Smooth01((9 - Z) / 9) * Detail::Smooth01((9.5 - std::fabs(V)) / 5) : 0; };
	// a strip of skin across the midline at the height of the folds
	const auto Strip = [](double U, double Z, double High) { return High * std::exp(-Sq((U + 10) / 1.2)) * Detail::Smooth01((3.5 - std::fabs(Z + 7)) / 1.5); };
	std::vector<FCase> Cases = {
		{"clean small", Clean(1.2), {}, All}, {"clean medium", Clean(4), {}, All}, {"clean large", Clean(6), {}, All},
		{"stops at a step", [](double U, double Z) { const double R = std::hypot(U, Z); return R < 8 ? .35 + Dome(U, Z, 8.5, 8.5, 1.2) : 0; }, {"SHAPE_EDGE_OUTLINE"}, {"SHAPE_SHARP_BEND"}},
		{"soft shelf inside", [](double U, double Z) { const double R = std::hypot(U, Z); return .5 * Detail::Smooth01((8.8 - R) / 1.6) + Dome(U, Z, 5, 5, 1.5); }, {"SHAPE_INNER_LEDGE"}, {}},
		{"top moved 2.5 cm out", [](double U, double Z) { return Dome(U - 2.5, Z, 9.5, 9.5, 4); }, {"SHAPE_MARKER_OFF_TOP"}, {"SHAPE_SECOND_CORNER", "SHAPE_RIDGE"}},
		{"second bulge outside", [](double U, double Z) { return Dome(U, Z, 6.5, 8, 4) + Dome(U - 6.5, Z, 3.5, 7, 3); }, {"SHAPE_SECOND_CORNER"}, {"SHAPE_RIDGE"}},
		{"upright ridge", [](double U, double Z) { const double R = Sq(Z / 8.5); return R < 1 ? 4.5 * Sq(1 - R) * std::max(0., 1 - std::sqrt(Sq(U / 8.) + .003)) : 0; }, {"SHAPE_RIDGE"}, {}},
		{"dent above", [](double U, double Z) { return Dome(U, Z, 8.5, 8.5, 4) - .8 * std::exp(-(Sq(U) + Sq(Z - 4.5)) / 1.6); }, {"SHAPE_LOCAL_BUMP"}, {"SHAPE_EDGE_OUTLINE"}},
		// on the curved wall the outer side turns out of sight, so a viewer in front sees an edge there: two straight lines meeting at a corner
		{"two straight edges", [](double U, double Z) { const double A = 40 * 3.14159265358979 / 180, Q = std::max(std::fabs(Z) * std::sin(A) + U * std::cos(A), std::hypot(U, Z) / 1.25) / 7.5; return Q < 1 ? 6 * Sq(1 - Q * Q) * (1 + Q * Q) : 0; }, {"SHAPE_STRAIGHT_EDGE"}, {}},
		// the same, short on the inner side and with a thin layer reaching far outward behind that edge, so the middle of its reach lies outside the edge
		{"straight edges, long tail", [](double U, double Z) { if (U < 0) U *= 2.5; if (Z > 0) Z *= 1.3; const double A = 40 * 3.14159265358979 / 180, Q = std::max(std::fabs(Z) * std::sin(A) + U * std::cos(A), std::hypot(U, Z) / 1.25) / 7.5; return (Q < 1 ? 6 * Sq(1 - Q * Q) * (1 + Q * Q) : 0) + Dome(U - 7, Z, 7.5, 6, 1); }, {"SHAPE_STRAIGHT_EDGE"}, {}},
		{"tall and narrow", [](double U, double Z) { return Dome(U, Z, 7, 10.5, 5); }, {"SHAPE_TALL"}, {}}, {"wide and low", [](double U, double Z) { return Dome(U, Z, 9, 7, 5); }, {}, {"SHAPE_TALL"}},
		// a full form that turns sharply into its fold, without and with a soft ridge above the fold, 2 mm high
		{"full underside", [](double U, double Z) { return Dome(U, Z, 8.5, 8.5, 7.5); }, {}, {"SHAPE_SECOND_LEVEL"}},
		{"second level underneath", [](double U, double Z) { return Dome(U, Z, 8.5, 8.5, 7.5) + (Z < 0 ? .2 * std::exp(-Sq((std::hypot(U, Z) - 5) / .8)) : 0); }, {"SHAPE_SECOND_LEVEL"}, {}},
		{"sides that meet in a groove", [](double U, double Z) { return Dome(U, Z, 14, 9.5, 6); }, {}, {"SHAPE_LOCAL_BUMP"}},
		{"a wide groove, finer mesh", [](double U, double Z) { return Dome(U, Z, 14, 9.5, 6) * (1 - .7 * std::exp(-Sq(U + 10) / .8)); }, {}, {"SHAPE_LOCAL_BUMP"}, 0.25},
		// a crease that runs around the front, and the same step up made softly
		{"a sharp crease", [](double U, double Z) { return 5 * std::max(0., 1 - std::max(0., std::hypot(U, Z) - 5) / 3) * (1 - Sq(std::hypot(U, Z) / 16)); }, {"SHAPE_SHARP_BEND"}, {}, 0.25},
		{"the same turn, rounded", [](double U, double Z) { return 5 * Detail::Smooth01((8.6 - std::hypot(U, Z)) / 4) * (1 - Sq(std::hypot(U, Z) / 16)); }, {}, Joins, 0.25},
		{"a strip joins the pair", [Strip](double U, double Z) { return Dome(U, Z, 8.5, 8.5, 7.5) + Strip(U, Z, .5); }, {"SHAPE_BRIDGE"}, {"SHAPE_FOLD_WRAP"}},
		{"skin barely raised between", [Strip](double U, double Z) { return Dome(U, Z, 8.5, 8.5, 7.5) + Strip(U, Z, .1); }, {}, Joins},
		// where the morph stops at a high step, its rim is a sharp edge as well. And two short creases side by side: each is too short to be a line, and the other does not make it one
		{"stops at a high step", [](double U, double Z) { const double R = std::hypot(U, Z); return R < 8 ? 1 + Dome(U, Z, 8.5, 8.5, 1.2) : 0; }, {"SHAPE_EDGE_OUTLINE", "SHAPE_SHARP_BEND"}, {}, 0.25},
		{"two short creases", [](double U, double Z) { const auto Nick = [&](double z) { return .32 * std::max(0., 1 - std::fabs(Z - z) / .4) * Detail::Smooth01((.3 - std::fabs(U - 4)) / .3); }; return Dome(U, Z, 9.5, 9.5, 4) + Nick(0) + Nick(.8); }, {}, {"SHAPE_SHARP_BEND"}, 0.2},
		// one sharp point near the edge of what moves, with moved skin on its inner side only: nothing along its line says it goes on
		{"one sharp point by the edge", [](double U, double Z) { return Dome(U, Z, 9.5, 9.5, 4) + .7 * std::max(0., 1 - std::fabs(U - 8) / .4) * Detail::Smooth01((.35 - std::fabs(Z)) / .3); }, {}, {"SHAPE_SHARP_BEND"}, 0.2},
		// a wall that meets the still skin above it at a hard angle, and the same made softly
		{"a hard crease above", [](double U, double Z) { return Dome(U, Z, 9.5, 9.5, 4) + 2.5 * std::max(0., 1 - std::fabs(Z - 6) / 1.5) * Detail::Smooth01((5 - std::fabs(U)) / 2); }, {"SHAPE_SHARP_CREASE"}, {"SHAPE_FOLDED_SKIN"}, 0.25},
		{"a soft crease above", [](double U, double Z) { return Dome(U, Z, 9.5, 9.5, 4) + 1.5 * Detail::Smooth01(1 - std::fabs(Z - 6) / 3) * Detail::Smooth01((5 - std::fabs(U)) / 2); }, {}, {"SHAPE_SHARP_CREASE", "SHAPE_FOLDED_SKIN"}, 0.25},
		// the lower edge rises to both ends, or turns down toward the midline
		{"fold runs out at both ends", [Shelf](double V, double Z) { return Shelf(V, Z, -7 + .03 * V * V); }, {}, Joins},
		{"fold drops at its inner end", [Shelf](double V, double Z) { return Shelf(V, Z, -7 + (V > 0 ? .03 : -.03) * V * V); }, {"SHAPE_FOLD_WRAP"}, {}},
	};
	for (const FCase& C : Cases)
	{
		const double S = C.Spacing; const int NU = static_cast<int>(50 / S), NZ = static_cast<int>(36 / S);
		FInput In; FTier Half{"Half", {}}, Full{"Full", {}};
		for (int z = 0; z <= NZ; ++z) for (int u = 0; u <= NU; ++u)
		{
			const double U = (u - NU / 2) * S, Z = (z - NZ / 2) * S; FVec3 P = Wall(U, Z); const FVec3 N = Unit(FVec3(P.X, P.Y, 0)); if (u == NU / 2) P.X -= .01; // real meshes keep their midline only roughly at zero
			 const double H = C.H(std::fabs(U) - 10, Z);
			// the marker's own relief: a small nub on a slightly raised disc
			const double R = std::hypot(std::fabs(U) - 10, Z), M = .6 * std::exp(-R * R / .3) + .15 * Detail::Smooth01((1.7 - R) / .5);
			In.Reference.push_back(P + N * M); Half.P.push_back(P + N * (M + .5 * H)); Full.P.push_back(P + N * (M + H));
			if (Z == 0 && std::fabs(std::fabs(U) - 10) < 1e-9) In.Markers.push_back(static_cast<int>(In.Reference.size()) - 1);
			if (u < NU && z < NZ) { const int a = z * (NU + 1) + u, b = a + 1, c = a + NU + 1, d = c + 1; if (u < NU / 2) { In.Tris.push_back({a, b, c}); In.Tris.push_back({b, d, c}); } else { In.Tris.push_back({a, b, d}); In.Tris.push_back({a, d, c}); } } // the same pattern on both sides
		}
		In.Tiers = {Half, Full}; const FResult R = DescribeShape(In); std::set<std::string> Got, Left, Right; for (const FNote& N : R.Notes) if (N.Tier == "Full") { Got.insert(N.Code); (N.Side == "left" ? Left : Right).insert(N.Code); }
		bool Ok = Left == Right && R.bValid && R.Tiers[1].Regions.size() == 2; for (const auto& W : C.Want) Ok &= Got.count(W) > 0; for (const auto& W : C.Never) Ok &= Got.count(W) == 0;
		if (R.bValid && std::strstr(C.Name, "groove")) for (const FRegion& G : R.Tiers[1].Regions) for (const FDeparture& D : G.Departures) { Ok &= std::fabs(D.Mm) < 1.5; if (bVerbose) std::printf("     %.2f mm at %.1f %.1f\n", D.Mm, D.OutCm, D.UpCm); } // 1.5 mm is where the sentences start to mention them
		double V = 0; for (int z = -400; z < 400; ++z) for (int u = -400; u < 600; ++u) { const double H = C.H(u * .025, z * .025); V += (H + H * H / 32) * .025 * .025; } // cylinder: a layer of height H over dU dZ
		if (R.bValid) { const double Vm = R.Tiers[1].Regions[0].VolumeMl; Ok &= std::fabs(Vm - V) < 0.03 * V + 1; std::printf("%s  %-22s volume %.0f (true %.0f)", Ok ? "ok  " : "FAIL", C.Name, Vm, V); } else std::printf("FAIL %s %s", C.Name, R.Error.c_str());
		for (const auto& G : Got) std::printf(" %s", G.c_str());
		std::printf("\n"); Bad += !Ok;
		if (bVerbose && R.bValid) { for (const FRegion& G : R.Tiers[1].Regions) std::printf("     second level %.2f, %.1f up, %.1f to fold\n", G.TerraceShare, G.TerraceUpCm, G.TerraceFoldCm); for (const FRegion& G : R.Tiers[1].Regions) std::printf("     edge %.1f cm, straight %.2f, turn %.0f, corner %.1f %.1f\n", G.SeenEdgeCm, G.SeenStraight, G.SeenTurnDeg, G.SeenCornerOutCm, G.SeenCornerUpCm); for (const FRegion& G : R.Tiers[1].Regions) std::printf("     sharp %.0f at %.1f %.1f, bridge %.2f, fold ends %.2f (drops %.2f) and %.2f\n", G.SharpBendDeg, G.SharpBendOutCm, G.SharpBendUpCm, G.BridgeCm, G.FoldInnerCm, G.FoldInnerDropCm, G.FoldOuterCm); for (const auto& X : R.Tiers[1].Sentences) std::printf("     %s\n", X.c_str()); for (const auto& N : R.Notes) std::printf("     [%s %s %s] %s\n", N.Code.c_str(), N.Tier.c_str(), N.Side.c_str(), N.Text.c_str()); for (const auto& X : R.Growth) std::printf("     %s\n", X.c_str()); }
	}
	// Edge cases on a flat panel: which way it faces, sinking instead of growing, and a morph of a few points
	const auto Panel = [&](bool bUp, double Depth, double Radius, bool bNormals)
	{
		FInput In; FTier Full{"Full", {}}; const int N = 60;
		for (int z = 0; z <= N; ++z) for (int x = 0; x <= N; ++x)
		{
			const double X = (x - N / 2) * .6, Z = (z - N / 2) * .6, H = Dome(X - 1, Z - 2, Radius, Radius, Depth);
			const auto At = [bUp](double A, double B, double C) { return bUp ? FVec3(A, -C, B) : FVec3(A, B, C); };
			In.Reference.push_back(At(X, 0, Z)); Full.P.push_back(At(X, H, Z)); if (bNormals) In.Normals.push_back(At(0, 1, 0));
			if (x < N && z < N) { const int a = z * (N + 1) + x, b = a + 1, c = a + N + 1, d = c + 1; In.Tris.push_back({a, b, c}); In.Tris.push_back({b, d, c}); }
		}
		In.Tiers = {Full}; return DescribeShape(In);
	};
	const auto Check = [&](const char* Name, bool Ok) { std::printf("%s  %s\n", Ok ? "ok  " : "FAIL", Name); Bad += !Ok; };
	const auto Same = [](double A, double B, double Tol) { return std::fabs(A - B) < Tol; };
	const FResult Front = Panel(false, 4, 10, true), Upward = Panel(true, 4, 10, true), Sunk = Panel(false, -4, 10, true), Tiny = Panel(false, .5, 1.3, true);
	const auto OneSided = [&]
	{
		FInput In; FTier Full{"Full", {}}; const int N = 60;
		for (int z = 0; z <= N; ++z) for (int x = 0; x <= N; ++x)
		{
			const double X = (x - N / 2) * .5, Z = (z - N / 2) * .5; In.Reference.push_back(FVec3(X, 0, Z)); In.Normals.push_back(FVec3(0, 1, 0));
			Full.P.push_back(FVec3(X, X < -.1 ? 0 : Dome(X - 5, Z, 9, 9, 4) * (1 - .8 * std::exp(-(Sq(X) + Sq(Z)) / 2)), Z));
			if (x < N && z < N) { const int a = z * (N + 1) + x, b = a + 1, c = a + N + 1, d = c + 1; In.Tris.push_back({a, b, c}); In.Tris.push_back({b, d, c}); }
		}
		In.Tiers = {Full}; return DescribeShape(In);
	};
	const FResult Single = OneSided();
	const auto One = [](const FResult& R) { return R.bValid && R.Tiers[0].Regions.size() == 1; };
	Check("facing up reads like facing forward", One(Front) && One(Upward) && Front.Frame.empty() && !Upward.Frame.empty() && Upward.Notes.empty()
		&& Same(Front.Tiers[0].Regions[0].OuterCm, Upward.Tiers[0].Regions[0].OuterCm, .01) && Same(Front.Tiers[0].Regions[0].UpperCm, Upward.Tiers[0].Regions[0].UpperCm, .01) && Upward.Tiers[0].Regions[0].OuterCm > 7);
	Check("sinking is not growth", One(Sunk) && Sunk.Tiers[0].Regions[0].DepthCm == 0 && Same(Sunk.Tiers[0].Regions[0].SinkCm, 4, .1) && Same(Sunk.Tiers[0].Regions[0].VolumeMl, -Front.Tiers[0].Regions[0].VolumeMl, 5));
	const auto Inner = [&] { for (const FDeparture& D : Single.Tiers[0].Regions[0].Departures) { if (bVerbose) std::printf("     %.2f mm at %.1f %.1f from %.1f\n", D.Mm, D.OutCm, D.UpCm, Single.Tiers[0].Regions[0].CentreOutCm); if (std::fabs(D.OutCm + Single.Tiers[0].Regions[0].CentreOutCm) < .6 && std::fabs(D.Mm) > 1.5) return true; } return false; };
	Check("a form on one side keeps its dent at the midline", One(Single) && !Single.Tiers[0].Regions[0].Side.empty() && Single.Tiers[0].Regions[0].Side != "middle" && Inner());
	Check("a few moved points are still described", One(Tiny) && Tiny.Tiers[0].Regions[0].DepthCm > .2);
	// A cap wider than the ring where it stands half as deep: its width is the cap's, not the ring's
	const auto Mushroom = []
	{
		FInput In; FTier Full{"Full", {}}; const int N = 120;
		for (int z = 0; z <= N; ++z) for (int x = 0; x <= N; ++x)
		{
			const double X = (x - N / 2) * .25, Z = (z - N / 2) * .25, Q = std::hypot(X, Z) / 7; In.Reference.push_back(FVec3(X + 20, 0, Z)); In.Normals.push_back(FVec3(0, 1, 0));
			Full.P.push_back(Q < 1 ? FVec3(20 + X * (1 + 2 * std::exp(-Sq((Q - .45) / .12))), 6 * (1 - Q * Q), Z) : In.Reference.back());
			if (x < N && z < N) { const int a = z * (N + 1) + x, b = a + 1, c = a + N + 1, d = c + 1; In.Tris.push_back({a, b, c}); In.Tris.push_back({b, d, c}); }
		}
		In.Tiers = {Full}; return DescribeShape(In);
	};
	const FResult Cap = Mushroom(); if (bVerbose && One(Cap)) std::printf("     raised %.1f high, %.1f wide\n", Cap.Tiers[0].Regions[0].RaisedHighCm, Cap.Tiers[0].Regions[0].RaisedWideCm);
	Check("a cap wider than its neck is as wide as the cap", One(Cap) && Same(Cap.Tiers[0].Regions[0].RaisedHighCm, 9.9, .3) && Same(Cap.Tiers[0].Regions[0].RaisedWideCm, 19.4, .3));
	// A slim triangle that overhangs all the way around, so its edge has no beginning or end, turned to several angles
	const auto Triangle = [](double Turn)
	{
		FInput In; FTier Full{"Full", {}}; const int N = 100; const double Rad = 3.14159265358979 / 180;
		for (int z = 0; z <= N; ++z) for (int x = 0; x <= N; ++x)
		{
			const double X = x * .4, Z = (z - N / 2) * .4, U = X - 20, W = Z; double Q = 0;
			for (const auto& Side : {std::array<double, 2>{78, 2.6}, std::array<double, 2>{-78, 2.6}, std::array<double, 2>{180, 4}}) Q = std::max(Q, (U * std::cos((Side[0] + Turn) * Rad) + W * std::sin((Side[0] + Turn) * Rad)) / Side[1]);
			const double Wider = Q < 1 ? .9 * std::sin(Q * 180 * Rad) : 0, H = Q < 1 ? 5 * (1 - Q * Q) : 0;
			In.Reference.push_back(FVec3(X, 0, Z)); In.Normals.push_back(FVec3(0, 1, 0)); Full.P.push_back(FVec3(X + U * Wider, H, Z + W * Wider));
			if (x < N && z < N) { const int a = z * (N + 1) + x, b = a + 1, c = a + N + 1, d = c + 1; In.Tris.push_back({a, b, c}); In.Tris.push_back({b, d, c}); }
		}
		In.Tiers = {Full}; return DescribeShape(In);
	};
	bool bAll = true;
	for (double Turn : {0., 100., 165., 260.})
	{
		const FResult R = Triangle(Turn); bool Is = false; for (const FNote& X : R.Notes) Is |= X.Code == "SHAPE_STRAIGHT_EDGE"; bAll &= Is;
		if (bVerbose && One(R)) { const FRegion& G = R.Tiers[0].Regions[0]; std::printf("     turned %.0f: edge %.1f cm, straight %.2f, turn %.0f\n", Turn, G.SeenEdgeCm, G.SeenStraight, G.SeenTurnDeg); }
	}
	Check("straight sides of an edge that closes on itself", bAll);
	// The same second level on a small closed ball, turned from the front to the side and beyond: every cut is a loop
	const auto Ball = [](double Turn, bool bLevel)
	{
		FInput In; FTier Full{"Full", {}}; const int NA = 180, NB = 90; const double Rad = 3.14159265358979 / 180, R0 = 7;
		for (int b = 0; b <= NB; ++b) for (int a = 0; a < NA; ++a)
		{
			const double La = (b * 180. / NB - 90) * Rad, Lo = a * 360. / NA * Rad; const FVec3 N(std::cos(La) * std::sin(Lo), std::cos(La) * std::cos(Lo), std::sin(La));
			const double Off = std::remainder(Lo - Turn * Rad, 360 * Rad), U = R0 * Off * std::cos(La), Z = R0 * La, R = std::hypot(U, Z);
			const double H = Dome(U, Z, 8.5, 8.5, bLevel ? 6 : 7.5) + (bLevel && Z < 0 ? .4 * std::exp(-Sq((R - 3.6) / .7)) : 0);
			In.Reference.push_back(N * R0); In.Normals.push_back(N); Full.P.push_back(N * (R0 + H)); if (R < .01) In.Markers.push_back(static_cast<int>(In.Reference.size()) - 1);
			if (b < NB) { const int p = b * NA + a, q = b * NA + (a + 1) % NA; In.Tris.push_back({p, p + NA, q}); In.Tris.push_back({q, p + NA, q + NA}); }
		}
		In.Tiers = {Full}; return DescribeShape(In);
	};
	bAll = true;
	for (double Turn : {60., 90., 130.}) for (bool bLevel : {false, true})
	{
		const FResult R = Ball(Turn, bLevel); bool Is = false; for (const FNote& X : R.Notes) { Is |= X.Code == "SHAPE_SECOND_LEVEL"; bAll &= X.Code != "SHAPE_TALL"; } bAll &= One(R) && Is == bLevel; // round, so not tall however far it turns
		if (bVerbose && One(R)) { const FRegion& G = R.Tiers[0].Regions[0]; std::printf("     turned %.0f: second level %.2f, %.1f to fold, faces %.0f %s\n", Turn, G.TerraceShare, G.TerraceFoldCm, G.FacingOutDeg, R.Frame.c_str()); }
	}
	Check("a second level on a closed form that faces sideways", bAll);
	// A full form that hangs over its fold. Its outline below the marker is laid out by how much it bends: evenly down the front, then a tight
	// turn that carries the skin under, then straight back up to the fold. With a second level, the front goes nearly straight and bends again
	struct FHang { std::vector<double> Down, Out; double Hang = 0, LevelDown = 0; }; // against the length along the skin, from the marker to the fold
	const auto Hanging = [](bool bLevel, double End, double Tight = 30, bool bRoll = false, bool bEarly = false, bool bHollow = false) // bRoll: round at the centre, less so below, then tighter all the way under in one long roll. bEarly: the turn starts higher, where the skin still faces 40 deg down, and is tightest there. bHollow: the front dips inward, then bends only as much as a rounded front does
	{
		FHang O; const double Step = .01; double Face = 0, D = 0, H = 0, Low = 0;
		for (double s = 0; s < End; s += Step)
		{
			O.Down.push_back(D); O.Out.push_back(H); if (s < 8.75) O.LevelDown = D; Low = std::max(Low, D);
			Face += Step * (bHollow && s < 11 ? s < 6 ? 5 : s < 7.5 ? -6 : s < 9.5 ? 7 : 3 : bEarly ? s < 8 ? 5 : s < 8.6 ? 36 : Face < 139 ? 20 : 0 : bRoll ? s < 1 ? 14 : s < 2 ? 14 - 7 * (s - 1) : s < 5.5 ? 7 : s < 8.5 ? 7 + 5 * (s - 5.5) / 3 : Face < 115 ? 12 : 0 : s < 11 ? !bLevel || s < 6 || s > 9.5 ? 5 : s < 7.5 ? 1 : s > 8 ? 9 : 5 : s < 11 + 84 / Tight ? Tight : 0); D += Step * std::cos(Face / Degrees(1)); H -= Step * std::sin(Face / Degrees(1));
		}
		for (double& X : O.Out) X -= H; // it ends on the wall
		O.Hang = Low - D; return O;
	};
	// Last, a tall form with that outline on its outer side: it bulges sideways past its base, and nothing hangs
	for (int Kind : {0, 1, 2, 3, 4, 5, 6, 7})
	{
		const bool bLevel = Kind == 1 || Kind == 4, bOutward = Kind == 2, bRoll = Kind == 5, bEarly = Kind == 6, bHollow = Kind == 7, bFar = Kind == 3 || Kind == 4; const FHang F = Hanging(bLevel, bFar ? 18.5 : bRoll ? 13.5 : bEarly ? 14.5 : 16, 30, bRoll, bEarly, bHollow); const double Rim = F.Down.back(), Deep = F.Out[0]; FInput In; FTier Full{"Full", {}}; const double S = .25; const int NU = 200, NZ = 160;
		for (int z = 0; z <= NZ; ++z) for (int u = 0; u <= NU; ++u)
		{
			const double U = (u - NU / 2) * S, Z = (z - NZ / 2) * S, V = std::fabs(U) - 10, R = std::hypot(V, Z), Q = R / Rim; double Far = R, H = 0; const double Tall = bOutward && std::fabs(V) < Rim ? Detail::Smooth01((19 - std::fabs(Z)) / 4) : 0;
			if (!bOutward && Q < 1)
			{
				// a plain dome above, blending into the hanging outline below
				const double W = R > 0 ? Detail::Smooth01((-Z / R - .1) / .6) : 0; const size_t k = static_cast<size_t>(Q * (F.Down.size() - 1));
				Far += W * (F.Down[k] - R); H = (1 - W) * Deep * std::pow(1 - Q * Q, 1.3) + W * F.Out[k];
			}
			double Wide = V; const double K = R > 0 ? Far / R : 1;
			if (Tall > 0) { const double q = std::fabs(V) / Rim; const size_t k = static_cast<size_t>(q * (F.Down.size() - 1)); H = Tall * (V > 0 ? F.Out[k] : Deep * std::pow(1 - q * q, 1.3)); if (V > 0) Wide = V + Tall * (F.Down[k] - V); }
			else Wide = V * K;
			const FVec3 P = Wall(U, Z), M = Wall(U < 0 ? -10 - Wide : 10 + Wide, Z * K), N = Unit(FVec3(M.X, M.Y, 0));
			In.Reference.push_back(P); In.Normals.push_back(Unit(FVec3(P.X, P.Y, 0))); Full.P.push_back(Q < 1 || Tall > 0 ? M + N * H : P);
			if (R < 1e-9) In.Markers.push_back(static_cast<int>(In.Reference.size()) - 1);
			if (u < NU && z < NZ) { const int a = z * (NU + 1) + u, b = a + 1, c = a + NU + 1, d = c + 1; if (u < NU / 2) { In.Tris.push_back({a, b, c}); In.Tris.push_back({b, d, c}); } else { In.Tris.push_back({a, b, d}); In.Tris.push_back({a, d, c}); } }
		}
		In.Tiers = {Full}; const FResult R = DescribeShape(In); std::set<std::string> Got; for (const FNote& X : R.Notes) Got.insert(X.Code);
		bool Ok = R.bValid && R.Tiers[0].Regions.size() == 2 && (bOutward || (!Got.count("SHAPE_SECOND_CORNER") && (Got.count("SHAPE_SECOND_LEVEL") > 0) == bLevel)); // only the hang is of interest on the tall form: its blunt lower end is a level of its own
		if (R.bValid) for (const FRegion& G : R.Tiers[0].Regions)
		{
			Ok &= std::fabs(G.HangCm - (bOutward ? 0 : F.Hang)) < .2 && (!bLevel || std::fabs(G.TerraceUpCm + F.LevelDown) < 1); // the planted bend, not the turn below it
			if (bVerbose) { std::printf("     hangs %.2f (built %.2f), second level %.2f at %.1f (planted %.1f)\n", G.HangCm, F.Hang, G.TerraceShare, G.TerraceUpCm, -F.LevelDown); for (const FSection& O : G.Sections) if (O.bLevel) std::printf("     level %+.1f: second corner %.1f at %+.1f\n", O.AtCm, O.SecondCorner, O.SecondCornerAtCm); }
		}
		if (bVerbose && R.bValid) { for (const auto& X : R.Tiers[0].Sentences) std::printf("     %s\n", X.c_str()); for (const FNote& X : R.Notes) std::printf("     [%s %s] %s\n", X.Code.c_str(), X.Side.c_str(), X.Text.c_str()); }
		Check(bHollow ? "a hollow across the front is no second level" : bEarly ? "a lower edge that is tightest while still in view is no second level" : bRoll ? "a form that hangs in one long roll has no second level" : bFar ? bLevel ? "a second level on the front of a form that hangs far" : "a form that hangs far over its fold" : bOutward ? "bulging outward past its base is not hanging" : bLevel ? "a second level on the front of a hanging form" : "a form that hangs over its fold", Ok);
	}
	// A crease all around a form that faces 40 deg up: it lies 5 cm from the marker as the form sees it, whatever the height in the world
	{
		FInput In; FTier Full{"Full", {}}; const double S = .25, r = 40 / Degrees(1); const int M = 120; const auto Tilt = [&](const FVec3& p) { return FVec3(p.X, p.Y * std::cos(r) - p.Z * std::sin(r), p.Y * std::sin(r) + p.Z * std::cos(r)); };
		for (int z = 0; z <= M; ++z) for (int u = 0; u <= M; ++u)
		{
			const double U = 15 + (u - M / 2) * S, Z = (z - M / 2) * S, R = std::hypot(U - 15, Z), H = 5 * std::max(0., 1 - std::max(0., R - 5) / 3) * (1 - Sq(R / 16));
			In.Reference.push_back(Tilt({U, 0, Z})); In.Normals.push_back(Tilt({0, 1, 0})); Full.P.push_back(Tilt({U, H, Z})); if (R < 1e-9) In.Markers.push_back(static_cast<int>(In.Reference.size()) - 1);
			if (u < M && z < M) { const int a = z * (M + 1) + u, b = a + 1, c = a + M + 1, d = c + 1; In.Tris.push_back({a, b, d}); In.Tris.push_back({a, d, c}); }
		}
		In.Tiers = {Full}; const FResult R = DescribeShape(In); bool Ok = R.bValid && R.Tiers[0].Regions.size() == 1;
		if (Ok) { const FRegion& G = R.Tiers[0].Regions[0]; Ok = G.SharpBendDeg > 55 && std::fabs(std::hypot(G.SharpBendOutCm, G.SharpBendUpCm) - 5) < .4; if (bVerbose) std::printf("     sharp %.0f at %.1f %.1f\n", G.SharpBendDeg, G.SharpBendOutCm, G.SharpBendUpCm); }
		Check("a crease on a form that faces upward", Ok);
	}
	// One point of a clean form pushed past its neighbours, so a face or two turn over: far too small for the outlines and fits
	for (int Kind : {0, 1, 2, 3}) // without it, above, low on a form too shallow to look for a fold on, and close to the midline: a form on one side has no groove there
	{
		const bool bPinch = Kind > 0; const double Deep = Kind == 2 ? .8 : 4, X0 = Kind == 3 ? 5 : 15, AtU = Kind == 3 ? -4 : 3, Push = Kind == 3 ? -1 : .6, AtZ = Kind == 2 ? -4 : Kind == 3 ? 0 : 4; FInput In; FTier Full{"Full", {}}; const double S = .5; const int M = 60; int At = -1;
		for (int z = 0; z <= M; ++z) for (int u = 0; u <= M; ++u)
		{
			const double U = X0 + (u - M / 2) * S, Z = (z - M / 2) * S; In.Reference.push_back({U, 0, Z}); In.Normals.push_back({0, 1, 0}); Full.P.push_back({U, Dome(U - X0, Z, 9.5, 9.5, Deep), Z});
			if (u == M / 2 && z == M / 2) In.Markers.push_back(static_cast<int>(In.Reference.size()) - 1);
			if (std::fabs(U - X0 - AtU) < 1e-9 && std::fabs(Z - AtZ) < 1e-9) At = static_cast<int>(In.Reference.size()) - 1;
			if (u < M && z < M) { const int a = z * (M + 1) + u, b = a + 1, c = a + M + 1, d = c + 1; In.Tris.push_back({a, b, d}); In.Tris.push_back({a, d, c}); }
		}
		if (bPinch) Full.P[At] = Full.P[At] + FVec3(Push, 0, 0);
		In.Tiers = {Full}; const FResult R = DescribeShape(In); bool Is = false; for (const FNote& X : R.Notes) Is |= X.Code == "SHAPE_FOLDED_SKIN";
		bool Ok = R.bValid && R.Tiers[0].Regions.size() == 1 && Is == bPinch; if (Ok && bPinch) { const FRegion& G = R.Tiers[0].Regions[0]; Ok = G.FoldedFaces > 0 && std::fabs(G.FoldedOutCm - AtU - Push / 2) < .6 && std::fabs(G.FoldedUpCm - AtZ) < .5; }
		Check(Kind == 0 ? "no face turned over" : Kind == 1 ? "a face pushed over its neighbours" : Kind == 2 ? "the same low on a shallow form" : "the same beside the midline on a form on one side", Ok);
	}
	// The same outline in upright columns that shrink to both sides, the overhang sooner than the depth, so the fold behind the form is known everywhere: it rises to both ends. Then
	// the skin turns under almost in an edge, and last the fold turns down toward the midline, where the front reaches over it
	// (and a pair so wide that the two nearly meet: a groove between them, no strip)
	for (int Kind : {0, 1, 2, 3})
	{
		for (bool bRear : {false, true}) // the same pair on the back of the wall reads the same
		{
		const bool bEdge = Kind == 1, bWrap = Kind == 2, bClose = Kind == 3; const FHang F = Hanging(false, 16, bEdge ? 120 : 30); const size_t Lowest = static_cast<size_t>(std::max_element(F.Down.begin(), F.Down.end()) - F.Down.begin()); double Opening = 0; for (size_t k = Lowest; k < F.Down.size(); ++k) if (F.Down[k] > F.Down.back() + .5 * F.Hang) Opening = 10 * F.Out[k]; // from the wall to the back of the hanging part, halfway up
		const double Rim = F.Down.back(), Deep = F.Out[0]; FInput In; FTier Full{"Full", {}}; const double S = .25; const int NU = 200, NZ = 160;
		for (int z = 0; z <= NZ; ++z) for (int u = 0; u <= NU; ++u)
		{
			const double U = (u - NU / 2) * S, Z = (z - NZ / 2) * S, V = std::fabs(U) - 10, Size = Detail::Smooth01(bClose ? (9.9 - std::fabs(V)) / .9 : (9.5 - std::fabs(V)) / 7), Low = Rim + (bClose ? 0 : bWrap && V < 0 ? .03 : -.03) * V * V; double Zn = Z, H = 0;
			if (Size > 0 && Z > -Low && Z < Rim)
			{
				if (Z >= 0) H = Size * Deep * Sq(1 - Sq(Z / Rim)); // it runs out softly at the top
				else { const double q = -Z / Low; const size_t k = static_cast<size_t>(q * (F.Down.size() - 1)); H = Size * F.Out[k]; Zn = -Low * q - Size * Size * (F.Down[k] - q * Rim); }
			}
			const FVec3 P = Wall(U, Z), N = Unit(FVec3(P.X, P.Y, 0)), M = Wall(U, Zn) + N * H;
			In.Reference.push_back(P); In.Normals.push_back(N); Full.P.push_back(M); if (std::fabs(V) < 1e-9 && Z == 0) In.Markers.push_back(static_cast<int>(In.Reference.size()) - 1);
			if (u < NU && z < NZ) { const int a = z * (NU + 1) + u, b = a + 1, c = a + NU + 1, d = c + 1; if (u < NU / 2) { In.Tris.push_back({a, b, c}); In.Tris.push_back({b, d, c}); } else { In.Tris.push_back({a, b, d}); In.Tris.push_back({a, d, c}); } }
		}
		if (bRear) { for (auto* X : {&In.Reference, &In.Normals, &Full.P}) for (FVec3& p : *X) p.Y = -p.Y; for (FTri& X : In.Tris) std::swap(X[1], X[2]); }
		In.Tiers = {Full}; const FResult R = DescribeShape(In); std::set<std::string> Got; for (const FNote& X : R.Notes) Got.insert(X.Code);
		bool Ok = R.bValid && R.Tiers[0].Regions.size() == 2; Ok &= bClose || (Got.count("SHAPE_SECOND_LEVEL") + Got.count("SHAPE_SHARP_CREASE") + Got.count("SHAPE_FOLDED_SKIN")) == 0; for (const auto& J : Joins) if (!bClose || J == "SHAPE_BRIDGE") Ok &= (Got.count(J) > 0) == (bEdge ? J == "SHAPE_SHARP_BEND" : bWrap && J == "SHAPE_FOLD_WRAP");
		if (R.bValid) for (const FRegion& G : R.Tiers[0].Regions)
		{
			Ok &= G.bHasFoldEnds && G.bHasBridge && std::fabs(G.ChannelDeepCm - F.Hang) < .3 && std::fabs(G.ChannelGapMm - Opening) < 2 && std::fabs(G.FoldMidCm + Rim) < .5;
			if (bVerbose) std::printf("     sharp %.0f at %.1f %.1f, bridge %.2f, fold at %.2f (built %.2f), ends %.2f (drops %.2f) and %.2f, opening %.2f deep (built %.2f), %.1f mm wide (built %.1f)\n", G.SharpBendDeg, G.SharpBendOutCm, G.SharpBendUpCm, G.BridgeCm, G.FoldMidCm, -Rim, G.FoldInnerCm, G.FoldInnerDropCm, G.FoldOuterCm, G.ChannelDeepCm, F.Hang, G.ChannelGapMm, Opening);
		}
		if (bVerbose) for (const FNote& X : R.Notes) std::printf("     [%s %s] %s\n", X.Code.c_str(), X.Side.c_str(), X.Text.c_str());
		Check((std::string(bEdge ? "a hanging form that turns under in a sharp edge" : bWrap ? "a hanging form that wraps around the inner end of its fold" : bClose ? "two hanging forms that nearly meet are not joined" : "a hanging form with a clean fold") + (bRear ? ", facing backward" : "")).c_str(), Ok);
		}
	}
	return Bad ? 1 : 0;
}
