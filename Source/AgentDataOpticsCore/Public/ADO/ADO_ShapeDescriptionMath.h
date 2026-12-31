// Copyright 2026 Solarian Industries LLC. All Rights Reserved.
// Measures a morphed region of a mesh and describes it in numbers and short sentences. Standard C++ only (no engine types),
// so the same code runs inside the lens and in the stand-alone checker under tools/shape_description.
//
// Input positions are centimetres in a character frame: X = character left, Y = forward, Z = up.
// Nothing here knows about body parts: a "region" is whatever the morphs move, a "marker" is any surface detail
// that should sit on top of the form (optional), and the "reference" is the surface the region grows out of.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifndef ADO_NS
	#include "ADO/ADO_Config.h"
#endif

namespace ADO_NS
{
namespace ShapeDescription
{
	struct FVec3
	{
		double X = 0.0, Y = 0.0, Z = 0.0;
		FVec3() = default;
		FVec3(double InX, double InY, double InZ) : X(InX), Y(InY), Z(InZ) {}
		FVec3 operator+(const FVec3& B) const { return {X + B.X, Y + B.Y, Z + B.Z}; }
		FVec3 operator-(const FVec3& B) const { return {X - B.X, Y - B.Y, Z - B.Z}; }
		FVec3 operator*(double S) const { return {X * S, Y * S, Z * S}; }
	};
	inline double Dot(const FVec3& A, const FVec3& B) { return A.X * B.X + A.Y * B.Y + A.Z * B.Z; }
	inline FVec3 Cross(const FVec3& A, const FVec3& B) { return {A.Y * B.Z - A.Z * B.Y, A.Z * B.X - A.X * B.Z, A.X * B.Y - A.Y * B.X}; }
	inline double Length(const FVec3& A) { return std::sqrt(Dot(A, A)); }
	inline FVec3 Unit(const FVec3& A) { const double L = Length(A); return L > 1e-12 ? A * (1.0 / L) : FVec3(); }
	inline double Degrees(double Radians) { return Radians * 57.29577951308232; }

	using FTri = std::array<int, 3>;
	using FPositions = std::vector<FVec3>;

	/** Limits for the "look here" notes. They only decide which measurements get a note; every number is reported either way. */
	struct FLimits
	{
		double EdgeSlopeDeg = 15.0;       // tilt of the skin where the morph stops, away from the lower side
		double EdgeSlopePerCm = 5.0;      // and that tilt for every cm the form stands out: a shallow form cannot hide its edge
		double LedgeDeg = 7.0;            // how much a shelf inside the region flattens between two steeper steps
		double LedgeShare = 0.25;         // share of directions that must show the shelf
		// Set by what a person accepted (up to 0.24) and rejected (from 0.29). The second one did not tell them apart (accepted up to 0.65), so it only notes extremes
		double MarkerOff = 0.27;          // marker to highest point, as a share of half the form's width
		double MassOff = 0.75;            // marker to the middle of the front half, same share
		double SecondCornerDegPerCm = 6.0;// how far a second bend stands out from the stretch before it
		double RidgeRatio = 1.85;         // tightest bend at the top of a level outline against that outline's average
		double RidgeDegPerCm = 12.0;
		double RidgeWideCm = 2.8;         // a wider bend is a tightly rounded front, not a ridge: it stays in the outline's words
		double HollowMm = 2.0;            // hollow between two bulges of one outline
		double DepartureMm = 2.5;         // local bump or dent against the smoothed form
		double TerraceShare = 0.3;        // second bend on the underside, in this share of downward cuts
		// height against width of the part that stands out more than half the full depth. Seen from the front a person accepted up to 1.38 and
		// rejected from 1.43; a round form that faces sideways looks narrow too, so it must also be tall square to the way it faces
		double TallFront = 1.45, TallAcross = 1.15;
		double EdgeStraight = 0.75;       // two straight stretches against the whole edge seen from the front; an ellipse has about 0.3
		double EdgeTurnDeg = 40.0;        // and the least turn between them
		// the next three come from a few shapes. Those without these faults: bend up to 51, skin between up to 0.1, inner end from 0.5 (from 0.2 on small
		// forms, whose fold hardly rises but does not drop either). One a person rejected for them, where they show: bend from 97, skin from 0.26, inner end up to -0.06
		double SharpBendDeg = 55.0;       // outward turn over 1 cm that the morph adds
		double CreaseDeg = 60.0;          // inward turn over 1 cm that the morph adds, away from the fold under the form
		double BridgeCm = 0.2;            // skin between a pair, off the reference at the height of their folds
		double FoldEndCm = 0.5;           // a fold that runs out rises by at least this toward its inner end; one that falls by as much from its highest place there has turned down
	};

	struct FTier { std::string Name; FPositions P; };

	struct FInput
	{
		FPositions Reference;             // same vertex order as every tier
		std::vector<FTri> Tris;
		std::vector<FTier> Tiers;         // in growth order
		FPositions Normals;               // optional: outward normals of the reference. Without them, what moves is taken to move mostly outward.
		std::vector<bool> Excluded;       // optional: vertices to leave out, such as arms
		std::vector<int> Markers;         // optional: at most one vertex for each region
		double MovedCm = 0.02;
		double MarkerRadiusCm = 2.0;      // relief around the marker that is bridged before the form is measured
		FLimits Limits;
	};

	struct FSection                       // one outline, cut level or upright
	{
		bool bLevel = true;
		double AtCm = 0.0;                // height (level) or sideways position (upright), relative to the centre
		double LengthCm = 0.0;
		int Bulges = 0;
		double MeanBend = 0.0;            // degrees per cm where the outline is rounded
		double MaxBend = 0.0;
		double MaxBendAtCm = 0.0;         // along the outline from the centre; + = outward or up
		double SecondCorner = 0.0;        // degrees per cm it stands out from the stretch before it
		double SecondCornerAtCm = 0.0;
		double FlatCm = 0.0;              // longest nearly straight stretch between the bends
		double FlatAtCm = 0.0;
		double HollowMm = 0.0;
		double HollowAtCm = 0.0;
		std::string Words;
		double MaxBendWideCm = 0.0;       // how long the outline stays above half of its tightest bend
	};

	struct FDeparture { double Mm = 0.0; double WideCm = 0.0; double OutCm = 0.0; double UpCm = 0.0; std::string Where; bool bLowerEdge = false; };

	/** A stretch that reads as a straight line from the front: an outline of the form, or a sharp bend running across it. */
	struct FLine
	{
		const char* Kind = "";            // "outer outline", "inner outline", "lower outline", "upper outline", "crease" (bends outward) or "groove" (bends inward)
		double LengthCm = 0.0, OffCm = 0.0; // and how far it strays from straight
		double FromOutCm = 0.0, FromUpCm = 0.0, ToOutCm = 0.0, ToUpCm = 0.0; // from the centre, seen from the front
		double BendDegPerCm = 0.0, WideCm = 0.0; // creases and grooves: added by the morph, on average along the line
		double Share = 0.0;               // length against the width of the form
	};

	/** One place along the fold under a form. */
	struct FFoldCut { double AlongCm = 0.0, UpCm = 0.0, DepthCm = 0.0, GapMm = 0.0; FVec3 P; }; // along the reference from the centre, + = outward; height against the centre; opening behind a hanging part: how high it reaches from the lowest skin, and its width at half that height

	struct FRegion
	{
		std::string Side;                 // "left", "right" or "middle"
		bool bHasMarker = false;
		double VolumeMl = 0.0, OuterShare = 0.0, UpperShare = 0.0;
		double MoveCm = 0.0;              // furthest any point moves, in any direction
		double SinkCm = 0.0;              // furthest any point sinks below the reference
		double DepthCm = 0.0;             // furthest the region stands off the reference
		double InnerCm = 0.0, OuterCm = 0.0, UpperCm = 0.0, LowerCm = 0.0; // centre to each edge, straight sideways or up
		double CentreOutCm = 0.0, CentreUpCm = 0.0; // centre in the character frame: distance from the midline, and height
		double FacingOutDeg = 0.0, FacingUpDeg = 0.0; // the front half as a whole
		double MarkerOutDeg = 0.0, MarkerUpDeg = 0.0; // the skin under the marker, relief removed
		// from the centre (the marker when there is one); + = outward / up
		double TopOutCm = 0.0, TopUpCm = 0.0;   // furthest point along the facing direction, marker relief removed
		double MassOutCm = 0.0, MassUpCm = 0.0; // middle of the front half
		double FarOutCm = 0.0, FarUpCm = 0.0;   // point furthest from the reference surface
		double FoldDeg = 0.0, FoldDownCm = 0.0; // sharpest inward turn below, over 1 cm, and how far below the centre
		double HangCm = 0.0;              // how far the lowest point of the form lies below the fold it hides; 0 when the skin runs into the fold without passing under
		double RaisedHighCm = 0.0, RaisedWideCm = 0.0, RaisedAcrossCm = 0.0; // the part that stands out more than half the full depth: height, width seen from the front, and width square to the way it faces
		double SharpBendDeg = 0.0, SharpBendOutCm = 0.0, SharpBendUpCm = 0.0; // the sharpest outward turn over 1 cm that the morph adds to skin in view, and where
		double CreaseDeg = 0.0, CreaseOutCm = 0.0, CreaseUpCm = 0.0; // the same inward, away from the fold under the form
		int FoldedFaces = 0; double FoldedOutCm = 0.0, FoldedUpCm = 0.0; // faces turned over against the skin around them, away from that fold, and where the largest is
		std::vector<FFoldCut> FoldLine;   // from the inner end to the outer end; empty without a fold
		bool bHasFoldEnds = false;
		double FoldMidCm = 0.0;           // height of the fold against the centre, around its middle
		double FoldInnerCm = 0.0, FoldOuterCm = 0.0; // height of the fold at its inner and outer end against its middle; below zero it drops toward that end
		double FoldInnerDropCm = 0.0;     // how far it falls to its inner end from the highest place on the way there
		double ChannelDeepCm = 0.0, ChannelGapMm = 0.0; // the opening behind a hanging part: deepest place, and its usual width at half depth
		bool bHasBridge = false; double BridgeCm = 0.0; // a pair with folds only, the same for both: how far the skin stands off the reference at the height of the folds, at the lowest place within 0.3 cm of the midline
		double EdgeSlopeDeg = 0.0, EdgeStepMm = 0.0; std::string EdgeWhere;
		double LedgeDeg = 0.0, LedgeShare = 0.0; std::string LedgeWhere;
		double TerraceShare = 0.0, TerraceUpCm = 0.0, TerraceFoldCm = 0.0; // a second outward bend on the underside: in what share of downward cuts, and typically how high above the centre (below is negative) and how far from the fold
		std::vector<FSection> Sections;
		std::vector<FDeparture> Departures;
		std::vector<FLine> Lines;         // longest first
		// the edge seen from the front, where the skin turns out of sight: its length, the share taken by its two longest straight stretches, and the corner between them, sideways and up in the character frame
		double SeenEdgeCm = 0.0, SeenStraight = 0.0, SeenTurnDeg = 0.0, SeenCornerOutCm = 0.0, SeenCornerUpCm = 0.0;
		size_t SentenceCount = 0;         // how many of the tier's sentences are about this region
	};

	struct FNote { std::string Code, Tier, Side, Text; };
	struct FTierResult { std::string Name; std::vector<FRegion> Regions; std::vector<std::string> Sentences; };
	struct FResult
	{
		bool bValid = false;
		std::string Error;
		std::vector<FTierResult> Tiers;
		std::vector<std::string> Growth;
		std::vector<FNote> Notes;
		std::string Frame;                // set when the form faces up or down and was tipped forward to be described
	};

	namespace Detail
	{
		inline std::string Fmt(const char* F, ...) { char B[512]; va_list A; va_start(A, F); std::vsnprintf(B, sizeof(B), F, A); va_end(A); return B; }

		/** Points in cubes, for "everything within R of here". */
		struct FGrid
		{
			double Cell; std::unordered_map<int64_t, std::vector<int>> Map; const FPositions& P;
			static int64_t Key(int64_t X, int64_t Y, int64_t Z) { return (X & 0x1FFFFF) << 42 | (Y & 0x1FFFFF) << 21 | (Z & 0x1FFFFF); }
			int64_t C(double V) const { return static_cast<int64_t>(std::floor(V / Cell)); }
			FGrid(const FPositions& InP, const std::vector<int>& Use, double InCell) : Cell(InCell), P(InP)
			{
				for (int V : Use) Map[Key(C(P[V].X), C(P[V].Y), C(P[V].Z))].push_back(V);
			}
			template <class F> void Near(const FVec3& Q, double R, F&& Fn) const
			{
				const int64_t N = static_cast<int64_t>(std::ceil(R / Cell)), X = C(Q.X), Y = C(Q.Y), Z = C(Q.Z);
				for (int64_t A = X - N; A <= X + N; ++A) for (int64_t B = Y - N; B <= Y + N; ++B) for (int64_t D = Z - N; D <= Z + N; ++D)
				{
					const auto It = Map.find(Key(A, B, D));
					if (It == Map.end()) continue;
					for (int V : It->second) { const FVec3 E = P[V] - Q; const double D2 = Dot(E, E); if (D2 <= R * R) Fn(V, D2); }
				}
			}
		};

		inline void Normals(const FPositions& P, const std::vector<FTri>& T, FPositions& N, std::vector<double>& Area)
		{
			N.assign(P.size(), FVec3()); Area.assign(P.size(), 0.0);
			for (const FTri& t : T)
			{
				const FVec3 F = Cross(P[t[1]] - P[t[0]], P[t[2]] - P[t[0]]); const double A = Length(F) / 6.0;
				for (int v : t) { N[v] = N[v] + F; Area[v] += A; }
			}
			for (FVec3& n : N) n = Unit(n);
		}

		/** Solves a small symmetric system in place. */
		template <int N> bool Solve(double (&A)[N][N], double (&B)[N])
		{
			for (int i = 0; i < N; ++i)
			{
				int p = i; for (int r = i + 1; r < N; ++r) if (std::fabs(A[r][i]) > std::fabs(A[p][i])) p = r;
				if (std::fabs(A[p][i]) < 1e-10) return false;
				for (int c = 0; c < N; ++c) std::swap(A[i][c], A[p][c]);
				std::swap(B[i], B[p]);
				for (int r = 0; r < N; ++r) if (r != i) { const double F = A[r][i] / A[i][i]; for (int c = i; c < N; ++c) A[r][c] -= F * A[i][c]; B[r] -= F * B[i]; }
			}
			for (int i = 0; i < N; ++i) B[i] /= A[i][i];
			return true;
		}

		inline double Smooth01(double X) { X = std::min(1.0, std::max(0.0, X)); return X * X * (3 - 2 * X); }

		inline std::vector<double> Blur(const std::vector<double>& V, double SigmaSteps)
		{
			const int N = static_cast<int>(V.size()), R = static_cast<int>(std::ceil(3 * SigmaSteps)); std::vector<double> O(N);
			for (int i = 0; i < N; ++i) { double S = 0, W = 0; for (int k = -R; k <= R; ++k) { const int j = i + k; if (j < 0 || j >= N) continue; const double w = std::exp(-0.5 * k * k / (SigmaSteps * SigmaSteps)); S += w * V[j]; W += w; } O[i] = S / W; }
			return O;
		}

		/** Where something is, seen from the front: a clock position plus plain words for the side. */
		inline std::string Where(double Out, double Up, bool bLeft, bool bMiddle)
		{
			const double R = std::hypot(Out, Up);
			if (R < 0.75) return "at the centre";
			const double A = Degrees(std::atan2(Out, Up)); // 0 = up, 90 = outward
			const char* Name = std::fabs(A) < 22.5 ? "above" : std::fabs(A) > 157.5 ? "below" : A > 0 ? (A < 67.5 ? "upper outer" : A < 112.5 ? "outer" : "lower outer") : (A > -67.5 ? "upper inner" : A > -112.5 ? "inner" : "lower inner");
			(void)bMiddle; (void)bLeft;
			return Fmt("%.1f cm from the centre, %s%s", R, Name, std::fabs(A) < 22.5 || std::fabs(A) > 157.5 ? "" : " side");
		}

		struct FOutlinePoint { FVec3 P, N, Before; double Moved; }; // Before: where the same piece of skin sits on the reference

		/** Cuts the mesh with a plane and follows the cut from triangle to triangle. */
		inline std::vector<std::vector<FOutlinePoint>> Cut(const FPositions& P, const FPositions& N, const FPositions& B0, const std::vector<double>& H, const std::vector<FTri>& T, const FVec3& Plane, double At)
		{
			const auto C = [&Plane](const FVec3& V) { return Dot(V, Plane); };
			std::map<std::pair<int, int>, int> Id; std::vector<FOutlinePoint> Pts; std::vector<std::vector<int>> Adj;
			for (const FTri& t : T)
			{
				int Found[2], n = 0;
				for (int k = 0; k < 3 && n < 2; ++k)
				{
					int a = t[k], b = t[(k + 1) % 3]; const double da = C(P[a]) - At, db = C(P[b]) - At;
					if ((da >= 0) == (db >= 0)) continue;
					if (a > b) std::swap(a, b);
					const auto Key = std::make_pair(a, b); auto It = Id.find(Key);
					if (It == Id.end())
					{
						const double x = C(P[a]) - At, y = C(P[b]) - At, w = x / (x - y);
						Pts.push_back({P[a] + (P[b] - P[a]) * w, N[a] + (N[b] - N[a]) * w, B0[a] + (B0[b] - B0[a]) * w, H[a] + (H[b] - H[a]) * w}); Adj.push_back({});
						It = Id.emplace(Key, static_cast<int>(Pts.size()) - 1).first;
					}
					Found[n++] = It->second;
				}
				if (n == 2) { Adj[Found[0]].push_back(Found[1]); Adj[Found[1]].push_back(Found[0]); }
			}
			std::vector<std::vector<FOutlinePoint>> Out; std::vector<bool> Seen(Pts.size(), false);
			for (int Pass = 0; Pass < 2; ++Pass) for (size_t s = 0; s < Pts.size(); ++s)
			{
				if (Seen[s] || (Pass == 0 && Adj[s].size() != 1)) continue;
				std::vector<FOutlinePoint> L; int Cur = static_cast<int>(s);
				while (Cur >= 0) { Seen[Cur] = true; L.push_back(Pts[Cur]); int Next = -1; for (int a : Adj[Cur]) if (!Seen[a]) { Next = a; break; } Cur = Next; }
				if (Pass == 1 && L.size() > 2) L.push_back(L.front());
				if (L.size() > 4) Out.push_back(std::move(L));
			}
			return Out;
		}
	}

	/** Everything that is the same for all tiers: welded topology, regions, and the reference surface. */
	class FDescriber
	{
	public:
		explicit FDescriber(const FInput& In) : I(In) {}

		FResult Run()
		{
			FResult R;
			if (I.Reference.empty() || I.Tris.empty() || I.Tiers.empty()) { R.Error = "no mesh or no tiers"; return R; }
			for (const FTier& X : I.Tiers) if (X.P.size() != I.Reference.size()) { R.Error = "tier " + X.Name + " has a different vertex count from the reference"; return R; }
			for (int M : I.Markers) if (M < 0 || M >= static_cast<int>(I.Reference.size())) { R.Error = "marker is not a vertex of the mesh"; return R; }
			if (!Prepare()) { R.Error = "none of the tiers moves the surface"; return R; }
			// "Up" and "outward" mean nothing on a form that faces straight up or down: tip it forward and say so
			if (!bTipped && std::fabs(Facing().Z) > 0.94)
			{
				const bool bUpward = Facing().Z > 0; FInput In = I;
				const auto Tip = [bUpward](FPositions& P) { for (FVec3& p : P) p = bUpward ? FVec3(p.X, p.Z, -p.Y) : FVec3(p.X, -p.Z, p.Y); };
				Tip(In.Reference); Tip(In.Normals); for (FTier& X : In.Tiers) Tip(X.P);
				FDescriber D(In); D.bTipped = true; R = D.Run();
				R.Frame = bUpward ? "This form faces up. It is described as if tipped to face forward: 'up' means toward the back, 'down' toward the front."
				                  : "This form faces down. It is described as if tipped to face forward: 'up' means toward the front, 'down' toward the back.";
				return R;
			}
			for (size_t k = 0; k < Tiers.size(); ++k)
			{
				FTierResult X; X.Name = I.Tiers[k].Name;
				for (const FSide& S : Sides) X.Regions.push_back(Measure(Tiers[k], S));
				Bridge(Tiers[k], X.Regions);
				for (FRegion& G : X.Regions) { const size_t First = X.Sentences.size(); Describe(X, G, R.Notes); G.SentenceCount = X.Sentences.size() - First; }
				R.Tiers.push_back(std::move(X));
			}
			Grow(R);
			R.bValid = true;
			return R;
		}

	private:
		struct FSide { std::string Name; double Sign; bool bMiddle; int Marker; double Hand = 1.0; }; // Hand: turns outward into the way the form faces, set once that is known
		const FInput& I;
		bool bTipped = false;
		double Dir = 1.0;                     // -1 when the tiers mostly sink into the reference
		std::vector<FTri> T;
		FPositions Ref, RefN;
		std::vector<double> RefA;
		std::vector<FPositions> Tiers;
		std::vector<bool> AnyMoved, Use;
		std::vector<int> Near;                // vertices worth measuring: the moved ones and what surrounds them
		std::vector<FSide> Sides;

		FVec3 Facing() const
		{
			FVec3 F; for (int v : Near) F = F + RefN[v] * (RefA[v] * std::max(0.0, Dir * Dot(Tiers.back()[v] - Ref[v], RefN[v])));
			return Length(F) > 1e-9 ? Unit(F) : F;
		}

		/** Volume between a tier and the reference; negative where the surface sinks. */
		template <typename F> void EachVolume(const FPositions& Tier, const FSide& S, F&& Add) const
		{
			const auto Mine = [&](int v) { return S.bMiddle || Ref[v].X * S.Sign > 0; };
			for (const FTri& t : T)
			{
				if (!Mine(t[0]) && !Mine(t[1]) && !Mine(t[2])) continue;
				if (Length(Tier[t[0]] - Ref[t[0]]) + Length(Tier[t[1]] - Ref[t[1]]) + Length(Tier[t[2]] - Ref[t[2]]) < 1e-6) continue;
				const FVec3 a = Ref[t[0]], b = Ref[t[1]], c = Ref[t[2]], d = Tier[t[0]] - a, e = Tier[t[1]] - b, f = Tier[t[2]] - c; double V = 0;
				for (double q : {0.1127016654, 0.5, 0.8872983346}) { const FVec3 x = a + d * q, y = b + e * q, z = c + f * q; V += (q == 0.5 ? 4.0 / 9 : 2.5 / 9) * Dot((d + e + f) * (1.0 / 3), Cross(y - x, z - x)) * 0.5; }
				const FVec3 m = (Tier[t[0]] + Tier[t[1]] + Tier[t[2]]) * (1.0 / 3); if (!S.bMiddle && m.X * S.Sign <= 0) continue;
				Add(V, m);
			}
		}

		bool Prepare()
		{
			// Weld: render meshes repeat vertices along UV and normal seams
			const int NIn = static_cast<int>(I.Reference.size()); std::vector<int> To(NIn, -1), Rep;
			std::map<std::array<int64_t, 6>, int> Seen; const FPositions& Last = I.Tiers.back().P;
			const auto Q = [](double V) { return static_cast<int64_t>(std::llround(V * 2000.0)); };
			for (int v = 0; v < NIn; ++v)
			{
				if (!I.Excluded.empty() && I.Excluded[v]) continue;
				const FVec3 &a = I.Reference[v], &b = Last[v]; const std::array<int64_t, 6> K = {Q(a.X), Q(a.Y), Q(a.Z), Q(b.X), Q(b.Y), Q(b.Z)};
				const auto It = Seen.find(K);
				if (It != Seen.end()) To[v] = It->second; else { To[v] = static_cast<int>(Rep.size()); Seen.emplace(K, To[v]); Rep.push_back(v); }
			}
			for (const FTri& t : I.Tris)
			{
				if (t[0] < 0 || t[1] < 0 || t[2] < 0 || t[0] >= NIn || t[1] >= NIn || t[2] >= NIn) continue;
				const FTri u = {To[t[0]], To[t[1]], To[t[2]]};
				if (u[0] >= 0 && u[1] >= 0 && u[2] >= 0 && u[0] != u[1] && u[1] != u[2] && u[0] != u[2]) T.push_back(u);
			}
			const int N = static_cast<int>(Rep.size());
			const auto Pick = [&](const FPositions& P) { FPositions O(N); for (int v = 0; v < N; ++v) O[v] = P[Rep[v]]; return O; };
			Ref = Pick(I.Reference); for (const FTier& X : I.Tiers) Tiers.push_back(Pick(X.P));
			AnyMoved.assign(N, false); int Count = 0; FVec3 Lo(1e18, 1e18, 1e18), Hi(-1e18, -1e18, -1e18);
			for (int v = 0; v < N; ++v)
			{
				for (const FPositions& P : Tiers) if (Length(P[v] - Ref[v]) > I.MovedCm) { AnyMoved[v] = true; break; }
				if (!AnyMoved[v]) continue;
				++Count;
				for (const FPositions* P : {&Ref, &Tiers.back()}) { const FVec3& p = (*P)[v]; Lo = {std::min(Lo.X, p.X), std::min(Lo.Y, p.Y), std::min(Lo.Z, p.Z)}; Hi = {std::max(Hi.X, p.X), std::max(Hi.Y, p.Y), std::max(Hi.Z, p.Z)}; }
			}
			if (Count == 0) return false;
			const double Pad = 6.0; Use.assign(N, false);
			for (int v = 0; v < N; ++v) { const FVec3& p = Ref[v]; Use[v] = AnyMoved[v] || (p.X > Lo.X - Pad && p.X < Hi.X + Pad && p.Y > Lo.Y - Pad && p.Y < Hi.Y + Pad && p.Z > Lo.Z - Pad && p.Z < Hi.Z + Pad); }
			T.erase(std::remove_if(T.begin(), T.end(), [&](const FTri& t) { return !(Use[t[0]] && Use[t[1]] && Use[t[2]]); }), T.end());
			Detail::Normals(Ref, T, RefN, RefA);
			// Outward side: from the given normals, else the side most of the movement goes to
			const auto Moved = [&] { double M = 0; for (int v = 0; v < N; ++v) M += RefA[v] * Dot(Tiers.back()[v] - Ref[v], RefN[v]); return M; };
			double Side = 0; if (I.Normals.size() == I.Reference.size()) for (int v = 0; v < N; ++v) Side += RefA[v] * Dot(I.Normals[Rep[v]], RefN[v]);
			if (Side == 0) Side = Moved();
			if (Side < 0) { for (FTri& t : T) std::swap(t[1], t[2]); Detail::Normals(Ref, T, RefN, RefA); }
			Dir = Moved() < 0 ? -1.0 : 1.0;
			for (int v = 0; v < N; ++v) if (Use[v] && RefA[v] > 0) Near.push_back(v);

			// One region or a mirrored pair? A pair has little growth on the midline.
			double Mid = 0, Max = 0, L = 0, Rr = 0;
			for (int v : Near) { const double h = Dir * Dot(Tiers.back()[v] - Ref[v], RefN[v]); Max = std::max(Max, h); if (std::fabs(Ref[v].X) < 1.0) Mid = std::max(Mid, h); (Ref[v].X > 0 ? L : Rr) += std::max(0.0, h) * RefA[v]; }
			const auto MarkerOn = [&](double Sign) { for (int m : I.Markers) if (To[m] >= 0 && (Sign == 0 || I.Reference[m].X * Sign > 0)) return To[m]; return -1; };
			const bool bPair = L > 0.2 * Rr && Rr > 0.2 * L && (Mid < 0.6 * Max || I.Markers.size() == 2);
			if (bPair) { Sides.push_back({"left", 1.0, false, MarkerOn(1)}); Sides.push_back({"right", -1.0, false, MarkerOn(-1)}); }
			else if (L > 5 * Rr) Sides.push_back({"left", 1.0, false, MarkerOn(0)});
			else if (Rr > 5 * L) Sides.push_back({"right", -1.0, false, MarkerOn(0)});
			else Sides.push_back({"middle", 1.0, true, MarkerOn(0)});
			return true;
		}

		/** Replaces the relief around the marker by the curved surface that fits the skin around it. */
		void BridgeMarker(FPositions& P, const FPositions& N, int M) const
		{
			const FVec3 C = P[M]; const double R0 = I.MarkerRadiusCm, R1 = 1.7 * R0; FVec3 W;
			for (int v : Near) { const double d = Length(P[v] - C); if (d > 0.6 * R0 && d < 1.3 * R0 && Dot(N[v], N[M]) > 0) W = W + N[v]; }
			W = Unit(W); if (Length(W) < 0.5) return;
			const FVec3 U = Unit(Cross(FVec3(0, 0, 1), W)), V = Cross(W, U); double A[6][6] = {}, B[6] = {}; int n = 0;
			for (int v : Near)
			{
				const FVec3 d = P[v] - C; const double r = Length(d); if (r < R0 || r > R1 || Dot(N[v], W) < 0.2) continue;
				const double x = Dot(d, U), y = Dot(d, V), z = Dot(d, W), w = 1.0 - 0.8 * (r - R0) / (R1 - R0), f[6] = {1, x, y, x * x, x * y, y * y}; ++n;
				for (int a = 0; a < 6; ++a) { B[a] += w * f[a] * z; for (int b = 0; b < 6; ++b) A[a][b] += w * f[a] * f[b]; }
			}
			if (n < 12 || !Detail::Solve(A, B)) return;
			for (int v : Near)
			{
				const FVec3 d = P[v] - C; const double r = Length(d); if (r > 1.2 * R0 || Dot(N[v], W) < -0.2) continue;
				const double x = Dot(d, U), y = Dot(d, V), k = 1.0 - Detail::Smooth01((r - 0.8 * R0) / (0.4 * R0));
				P[v] = P[v] + W * (k * (B[0] + B[1] * x + B[2] * y + B[3] * x * x + B[4] * x * y + B[5] * y * y - Dot(d, W)));
			}
		}

		// an outline looks straight where it bends less than this (degrees per cm) for at least this long
		static constexpr double StraightBend = 2.0, StraightCm = 0.8;

		/** One cut through a region, resampled evenly from inner to outer or from bottom to top. */
		struct FTrace
		{
			double Step = 0.2;
			std::vector<double> X, Y, NX, NY, X0, Y0, Hs, K, K0; // position (evened out over 0.5 cm), normal, reference position, height, and bend in deg/cm now and in the reference
			std::vector<double> RawX, RawY;                      // as cut: evening out rounds off a tight fold
			int Num() const { return static_cast<int>(X.size()); }
		};

		FTrace Trace(const FPositions& P, const FPositions& N, const FPositions& B0, const std::vector<double>& H, const FSide& S, bool bLevel, double Offset, const FVec3& C, const FVec3& Side, double Edge) const
		{
			const FVec3 Plane = bLevel ? FVec3(0, 0, 1) : Side, E1 = bLevel ? FVec3(1, 0, 0) : FVec3(-Side.Y * S.Hand, Side.X * S.Hand, 0), E2 = bLevel ? FVec3(0, 1, 0) : FVec3(0, 0, 1);
			return Trace(P, N, B0, H, S, Plane, E1, E2, bLevel ? FVec3(S.Sign, 0, 0) : E2, Dot(C, Plane) + Offset, Edge);
		}

		/** The same in any plane, drawn on the axes E1 and E2 and running towards To. */
		FTrace Trace(const FPositions& P, const FPositions& N, const FPositions& B0, const std::vector<double>& H, const FSide& S, const FVec3& Plane, const FVec3& E1, const FVec3& E2, const FVec3& To, double At, double Edge) const
		{
			FTrace O; auto &X = O.X, &Y = O.Y, &NX = O.NX, &NY = O.NY, &X0 = O.X0, &Y0 = O.Y0, &Hs = O.Hs;
			std::vector<Detail::FOutlinePoint> Best; double Most = 0;
			for (auto& L : Detail::Cut(P, N, B0, H, T, Plane, At + 1e-5))
			{
				// keep one stretch: this side only, from the first to the last moved point, plus a little still skin
				double M = 0; for (size_t i = 1; i < L.size(); ++i) if (L[i].Moved > Edge && (S.bMiddle || L[i].P.X * S.Sign > 0)) M += Length(L[i].P - L[i - 1].P);
				if (M > Most) { Most = M; Best = L; }
			}
			if (Most < 3.0) return O;
			const auto Mine = [&](const Detail::FOutlinePoint& Q) { return Q.Moved > Edge && (S.bMiddle || Q.P.X * S.Sign > 0); };
			if (Length(Best.front().P - Best.back().P) < 1e-9)
			{
				// a loop: open it in the middle of its longest still stretch, whichever way the form faces; at the back if all of it moved
				Best.pop_back(); const size_t m = Best.size(); size_t Low = 0, From = m; for (size_t i = 0; i < m; ++i) { if (Best[i].P.Y < Best[Low].P.Y) Low = i; if (From == m && Mine(Best[i])) From = i; }
				double Run = 0, Longest = 0; size_t Start = From;
				for (size_t k = 1; k <= m && From < m; ++k)
				{
					const size_t i = (From + k) % m; Run += Length(Best[i].P - Best[(i + m - 1) % m].P); if (!Mine(Best[i])) continue;
					if (Run > Longest && (Start + 1) % m != i) { Longest = Run; double Half = 0; size_t j = Start; while (Half < Run / 2) { Half += Length(Best[(j + 1) % m].P - Best[j].P); j = (j + 1) % m; } Low = j; }
					Run = 0; Start = i;
				}
				std::rotate(Best.begin(), Best.begin() + Low, Best.end());
			}
			int a = 0, b = static_cast<int>(Best.size()) - 1; while (a < b && !Mine(Best[a])) ++a; while (b > a && !Mine(Best[b])) --b;
			double Ex = 0; while (a > 0 && Ex < 2.0) { Ex += Length(Best[a].P - Best[a - 1].P); --a; } Ex = 0; while (b + 1 < static_cast<int>(Best.size()) && Ex < 2.0) { Ex += Length(Best[b].P - Best[b + 1].P); ++b; }
			Best = std::vector<Detail::FOutlinePoint>(Best.begin() + a, Best.begin() + b + 1);
			// run from inner to outer, or from bottom to top
			if (Dot(Best.back().P - Best.front().P, To) < 0) std::reverse(Best.begin(), Best.end());

			const double Step = O.Step; double Left = 0;
			const auto Put = [&](const FVec3& p, const FVec3& n, const FVec3& p0, double h) { X.push_back(Dot(p, E1)); Y.push_back(Dot(p, E2)); NX.push_back(Dot(n, E1)); NY.push_back(Dot(n, E2)); X0.push_back(Dot(p0, E1)); Y0.push_back(Dot(p0, E2)); Hs.push_back(h); };
			Put(Best[0].P, Best[0].N, Best[0].Before, Best[0].Moved);
			for (size_t i = 1; i < Best.size(); ++i)
			{
				const Detail::FOutlinePoint &A = Best[i - 1], &B = Best[i]; const double L = Length(B.P - A.P); double At2 = Step - Left;
				while (At2 <= L) { const double w = At2 / L; Put(A.P + (B.P - A.P) * w, A.N + (B.N - A.N) * w, A.Before + (B.Before - A.Before) * w, A.Moved + (B.Moved - A.Moved) * w); At2 += Step; }
				Left = L - (At2 - Step);
			}
			const int n = O.Num(); if (n < 20) return FTrace();
			// degrees per cm of this outline; for the reference, how much the same skin already turned there
			const auto Bends = [&](std::vector<double>& U, std::vector<double>& V)
			{
				U = Detail::Blur(U, 0.5 / Step); V = Detail::Blur(V, 0.5 / Step); std::vector<double> B(n, 0.0);
				for (int i = 1; i + 1 < n; ++i)
				{
					const double ax = U[i] - U[i - 1], ay = V[i] - V[i - 1], bx = U[i + 1] - U[i], by = V[i + 1] - V[i];
					if (std::hypot(ax, ay) < 1e-4 || std::hypot(bx, by) < 1e-4) continue;
					const double Turn = std::atan2(ax * by - ay * bx, ax * bx + ay * by), Out = ax * NY[i] - ay * NX[i]; // Out > 0: outside lies to the left of travel
					B[i] = Degrees(Turn) / Step * (Out > 0 ? -1.0 : 1.0);
				}
				return Detail::Blur(B, 0.5 / Step);
			};
			O.RawX = X; O.RawY = Y; O.K = Bends(X, Y); O.K0 = Bends(X0, Y0);
			return O;
		}

		/** The highest fold hidden behind a hanging part, inward and outward of the centre, as height above the centre. */
		struct FHidden { double InnerCm = -1e18, OuterCm = -1e18; };

		FSection Outline(const FPositions& P, const FPositions& N, const FPositions& B0, const std::vector<double>& H, const FSide& S, bool bLevel, double Offset, const FVec3& C, const FVec3& Side, double Edge, const FHidden& Hidden) const
		{
			FSection O; O.bLevel = bLevel; O.AtCm = Offset;
			const FTrace R = Trace(P, N, B0, H, S, bLevel, Offset, C, Side, Edge); const int n = R.Num(); if (n == 0) return O;
			const double Step = R.Step; const auto &X = R.X, &Y = R.Y, &NX = R.NX, &NY = R.NY, &X0 = R.X0, &Y0 = R.Y0, &Hs = R.Hs, &K = R.K, &K0 = R.K0;
			const FVec3 E1 = bLevel ? FVec3(1, 0, 0) : FVec3(-Side.Y * S.Hand, Side.X * S.Hand, 0), E2 = bLevel ? FVec3(0, 1, 0) : FVec3(0, 0, 1);
			int Mid = 0; double D = 1e18; for (int i = 0; i < n; ++i) { const double d = std::hypot(X[i] - Dot(C, E1), Y[i] - Dot(C, E2)); if (d < D) { D = d; Mid = i; } }
			const auto S0 = [&](int i) { return (i - Mid) * Step; };
			// the rounded part lies between the two feet, where the outline turns inward to meet the surface around it
			int f = 2, l = n - 3; while (f < l && K[f] < 2.0) ++f; while (l > f && K[l] < 2.0) --l;
			if (l - f < 8) return O;
			O.LengthCm = (l - f) * Step; int Top = f; for (int i = f; i <= l; ++i) if (K[i] > K[Top]) Top = i;
			{ double Turn = 0, Wide = 0; for (int i = f; i <= l; ++i) if (K[i] > 2.0) { Turn += K[i]; ++Wide; } O.MeanBend = Turn / std::max(1.0, Wide); } O.MaxBend = K[Top]; O.MaxBendAtCm = S0(Top);
			{ int p = Top, q = Top; while (p > 0 && K[p - 1] > 0.5 * K[Top]) --p; while (q + 1 < n && K[q + 1] > 0.5 * K[Top]) ++q; O.MaxBendWideCm = (q - p + 1) * Step; }
			// the raised part: beyond it the outline belongs to the surface around the form, whose own bends are not faults
			int hf = f, hl = l; { double Most2 = 0; for (int i = f; i <= l; ++i) Most2 = std::max(Most2, Hs[i]); while (hf < hl && Hs[hf] < 0.25 * Most2) ++hf; while (hl > hf && Hs[hl] < 0.25 * Most2) --hl; }
			// a second corner: another local maximum, at least 3 cm from the tightest bend, with a calmer stretch between;
			// less any second corner the reference already had there. Below its hidden fold a hanging part is cut all the way around, and
			// where that outline turns out of sight it bends as any closed outline must: its ends are not corners
			const auto IsEnd = [&](int i) { return bLevel && Offset < (i < Mid ? Hidden.InnerCm : Hidden.OuterCm) && NX[i] * Side.Y * -S.Sign + NY[i] * Side.X * S.Sign < 0.5 * std::hypot(NX[i], NY[i]); };
			int Main = -1; for (int i = f; i <= l; ++i) if (!IsEnd(i) && (Main < 0 || K[i] > K[Main])) Main = i;
			for (int i = hf + 1; i < hl && Main >= 0; ++i) if (std::abs(i - Main) * Step >= 3.0 && K[i] >= K[i - 1] && K[i] >= K[i + 1] && !IsEnd(i))
			{
				// two corners are only seen as two when the outline between them looks straight, or hollow, for a while
				int Run = 0, Straight = 0; for (int j = std::min(i, Main); j <= std::max(i, Main); ++j) { Run = K[j] > StraightBend ? 0 : Run + 1; Straight = std::max(Straight, Run); }
				if (Straight * Step < StraightCm) continue;
				double Lo = K[i], Lo0 = K0[i]; for (int j = std::min(i, Main); j <= std::max(i, Main); ++j) { Lo = std::min(Lo, K[j]); Lo0 = std::min(Lo0, K0[j]); }
				double Was = Lo0; for (int j = std::max(0, i - 5); j <= std::min(n - 1, i + 5); ++j) Was = std::max(Was, K0[j]);
				const double Rise = K[i] - Lo - (Was - Lo0); if (Rise > O.SecondCorner) { O.SecondCorner = Rise; O.SecondCornerAtCm = S0(i); }
			}
			std::string W; int i = f; bool bIn = false;
			while (i <= l)
			{
				const int Kind = K[i] > StraightBend ? 1 : K[i] < -StraightBend ? -1 : 0; int j = i; double Turn = 0, Peak = 0; int Pk = i;
				while (j <= l && (K[j] > StraightBend ? 1 : K[j] < -StraightBend ? -1 : 0) == Kind) { Turn += K[j] * Step; if (std::fabs(K[j]) > Peak) { Peak = std::fabs(K[j]); Pk = j; } ++j; }
				const double Len = (j - i) * Step;
				if (Kind == 1 && Turn > 12) { if (!bIn) ++O.Bulges; bIn = true; W += Detail::Fmt("%sbends %.0f deg over %.1f cm (tightest %.0f deg/cm at %+.1f)", W.empty() ? "" : ", then ", Turn, Len, Peak, S0(Pk)); }
				else if (Kind <= 0 && Len >= StraightCm)
				{
					if (Kind == 0) { if (Len > O.FlatCm) { O.FlatCm = Len; O.FlatAtCm = S0((i + j) / 2); } W += Detail::Fmt("%snearly straight for %.1f cm at %+.1f", W.empty() ? "" : ", then ", Len, S0((i + j) / 2)); }
					bIn = false;
				}
				i = j;
			}
			// hollows: how far the outline drops behind a straight edge laid across it, inside the raised part only. The foot where
			// the form meets the surface around it is hollow by nature. What the reference already had there is taken off.
			for (int p = hf; p < hl; )
			{
				if (K[p] >= 0) { ++p; continue; }
				int q = p; while (q < hl && K[q] < 0) ++q;
				int u = p, v = q; bool bGo = true; double Deep = 0; int At3 = p;
				while (bGo) { bGo = false; for (int k : {0, 1}) { int nu = k ? u : std::max(hf, u - 1), nv = k ? std::min(hl, v + 1) : v; if (nu == u && nv == v) continue; double Dm = 0; int Am = p; const double cx = X[nv] - X[nu], cy = Y[nv] - Y[nu], cl = std::max(1e-6, std::hypot(cx, cy)); for (int m = p; m <= q; ++m) { const double d = -((X[m] - X[nu]) * cy - (Y[m] - Y[nu]) * cx) / cl; const double s = cx * NY[m] - cy * NX[m] > 0 ? -1.0 : 1.0; if (s * d > Dm) { Dm = s * d; Am = m; } } if (Dm > Deep + 1e-6) { Deep = Dm; At3 = Am; u = nu; v = nv; bGo = true; } } }
				{ const double cx = X0[v] - X0[u], cy = Y0[v] - Y0[u], cl = std::max(1e-6, std::hypot(cx, cy)), d = -((X0[At3] - X0[u]) * cy - (Y0[At3] - Y0[u]) * cx) / cl, s = cx * NY[At3] - cy * NX[At3] > 0 ? -1.0 : 1.0; Deep -= std::max(0.0, s * d); }
				if (Deep * 10 > O.HollowMm) { O.HollowMm = Deep * 10; O.HollowAtCm = S0(At3); }
				p = q + 1;
			}
			if (O.HollowMm > 0.5) W += Detail::Fmt(", with a hollow %.1f mm deep at %+.1f", O.HollowMm, O.HollowAtCm);
			O.Words = W;
			return O;
		}

		FRegion Measure(const FPositions& Tier, const FSide& Of) const
		{
			FSide S = Of;
			FRegion G; G.Side = S.Name; G.bHasMarker = S.Marker >= 0; const int N = static_cast<int>(Ref.size());
			FPositions P = Tier, PN; std::vector<double> A, H(N, 0.0), Off(N, 0.0); Detail::Normals(P, T, PN, A);
			FPositions B0 = Ref, B0N = RefN; // the reference with its own marker relief bridged the same way
			if (G.bHasMarker) { BridgeMarker(P, PN, S.Marker); Detail::Normals(P, T, PN, A); BridgeMarker(B0, B0N, S.Marker); std::vector<double> Unused; Detail::Normals(B0, T, B0N, Unused); }
			const auto Mine = [&](int v) { return S.bMiddle || Ref[v].X * S.Sign > 0; };
			double Peak = 0; int Far = -1;
			for (int v : Near) { H[v] = Length(Tier[v] - Ref[v]) > I.MovedCm ? Dot(P[v] - B0[v], B0N[v]) : 0.0; }
			// distance to the reference surface, not along the morph, so sliding skin does not count as depth
			{
				const Detail::FGrid RG(B0, Near, 1.5);
				for (int v : Near) { if (!Mine(v) || H[v] <= 0.05) continue; double R = 3.0, B = 1e18; int J = -1; while (J < 0 && R < 60) { RG.Near(P[v], R, [&](int j, double d2) { if (d2 < B) { B = d2; J = j; } }); R *= 2; } const double e = J < 0 ? 0.0 : B > 1.0 ? std::sqrt(B) : std::max(0.0, Dot(P[v] - B0[J], B0N[J])); Off[v] = e; if (e > Peak) { Peak = e; Far = v; } }
			}
			for (int v : Near) if (Mine(v)) { G.MoveCm = std::max(G.MoveCm, Length(Tier[v] - Ref[v])); G.SinkCm = std::max(G.SinkCm, -Dot(Tier[v] - Ref[v], RefN[v])); }
			G.DepthCm = Peak;
			if (Far < 0) { EachVolume(Tier, S, [&](double V, const FVec3&) { G.VolumeMl += V; }); EdgeOutline(Tier, S, G); return G; }
			const double Edge = std::max(0.05, 0.03 * Peak);

			// facing direction and centre
			FVec3 F, C; double W = 0;
			for (int v : Near) if (Mine(v) && H[v] > 0.5 * Peak) F = F + PN[v] * A[v];
			F = Unit(F);
			if (G.bHasMarker)
			{
				C = P[S.Marker]; FVec3 M;
				for (int v : Near) if (Length(P[v] - C) < 1.3 * I.MarkerRadiusCm && Dot(PN[v], PN[S.Marker]) > 0) M = M + PN[v] * A[v];
				M = Unit(M); G.MarkerOutDeg = Degrees(std::atan2(M.X * S.Sign, M.Y)); G.MarkerUpDeg = Degrees(std::asin(std::max(-1.0, std::min(1.0, M.Z))));
			}
			const FVec3 Out = Unit(Cross(F, FVec3(0, 0, 1)) * (Cross(F, FVec3(0, 0, 1)).X * S.Sign > 0 ? 1.0 : -1.0)), Up = Unit(FVec3(0, 0, 1) - F * F.Z);
			S.Hand = Out.X * F.Y - Out.Y * F.X < 0 ? -1.0 : 1.0; // so an upright cut always has the front of the form ahead, also on a form that faces backward
			G.FacingOutDeg = Degrees(std::atan2(F.X * S.Sign, F.Y)); G.FacingUpDeg = Degrees(std::asin(std::max(-1.0, std::min(1.0, F.Z))));
			double Best = -1e18; for (int v : Near) if (Mine(v) && H[v] > 0.3 * Peak) Best = std::max(Best, Dot(P[v], F));
			// the top is the middle of the last 1.5 mm, so one vertex cannot decide it
			FVec3 Top; W = 0; for (int v : Near) if (Mine(v) && H[v] > 0.3 * Peak) { const double d = Best - Dot(P[v], F); if (d < 0.15) { const double w = A[v] * (0.15 - d); Top = Top + P[v] * w; W += w; } } if (W > 0) Top = Top * (1.0 / W);
			if (!G.bHasMarker) C = Top;
			const auto Rel = [&](const FVec3& p, double& O, double& U) { const FVec3 d = p - C; O = Dot(d, Out); U = Dot(d, Up); };
			Rel(Top, G.TopOutCm, G.TopUpCm); Rel(P[Far], G.FarOutCm, G.FarUpCm); G.CentreOutCm = C.X * S.Sign; G.CentreUpCm = C.Z;
			double Back = 1e18; for (int v : Near) if (Mine(v) && H[v] > Edge) Back = std::min(Back, Dot(Ref[v], F));
			{ FVec3 M; W = 0; const double Half = 0.5 * (Best + std::max(Back, Best - 2 * Peak)); for (int v : Near) if (Mine(v) && H[v] > Edge && Dot(P[v], F) > Half) { const double w = A[v] * std::max(0.0, Dot(PN[v], F)); M = M + P[v] * w; W += w; } if (W > 0) Rel(M * (1.0 / W), G.MassOutCm, G.MassUpCm); }

			// how high and wide the part is that stands out more than half the full depth: the thin slopes around it hide a tall form
			{
				double Lo[3] = {1e18, 1e18, 1e18}, Hi[3] = {-1e18, -1e18, -1e18}; const FVec3 Axes[3] = {FVec3(0, 0, 1), FVec3(1, 0, 0), Out};
				const auto Take = [&](const FVec3& X) { for (int i = 0; i < 3; ++i) { Lo[i] = std::min(Lo[i], Dot(X, Axes[i])); Hi[i] = std::max(Hi[i], Dot(X, Axes[i])); } };
				for (int v : Near) if (Mine(v) && Off[v] > 0.5 * Peak) Take(P[v]);
				// and exactly to where it ends, between the vertices
				for (const FTri& t : T) for (int k = 0; k < 3; ++k)
				{
					const int a = t[k], b = t[(k + 1) % 3]; const double Ha = Off[a] - 0.5 * Peak, Hb = Off[b] - 0.5 * Peak; if (!Mine(a) || !Mine(b) || (Ha > 0) == (Hb > 0)) continue;
					Take(P[a] + (P[b] - P[a]) * (Ha / (Ha - Hb)));
				}
				if (Hi[0] > Lo[0]) { G.RaisedHighCm = Hi[0] - Lo[0]; G.RaisedWideCm = Hi[1] - Lo[1]; G.RaisedAcrossCm = Hi[2] - Lo[2]; }
			}

			// volume between the tier and the reference, split at the centre
			EachVolume(Tier, S, [&](double V, const FVec3& m) { G.VolumeMl += V; if (Dot(m - C, Out) > 0) G.OuterShare += V; if (m.Z > C.Z) G.UpperShare += V; });
			if (std::fabs(G.VolumeMl) > 1e-6) { G.OuterShare /= G.VolumeMl; G.UpperShare /= G.VolumeMl; }

			// reach to each side, on the band of skin level with the centre or straight above and below it
			for (int v : Near) if (Mine(v) && H[v] > Edge)
			{
				const double o = Dot(P[v] - C, Out), u = P[v].Z - C.Z;
				if (std::fabs(u) < 1.5) { G.OuterCm = std::max(G.OuterCm, o); G.InnerCm = std::max(G.InnerCm, -o); }
				if (std::fabs(o) < 1.5) { G.UpperCm = std::max(G.UpperCm, u); G.LowerCm = std::max(G.LowerCm, -u); }
			}

			if (Peak > 1.0)
			{
				const FHidden Hidden = Hang(P, PN, B0, H, S, C, Out, Edge, G);
				for (double k : {-0.6, -0.3, 0.0, 0.3, 0.6}) { FSection O = Outline(P, PN, B0, H, S, true, k * (k < 0 ? G.LowerCm : G.UpperCm), C, Out, Edge, Hidden); if (O.LengthCm > 0) G.Sections.push_back(O); }
				for (double k : {-0.6, -0.3, 0.0, 0.3, 0.6}) { FSection O = Outline(P, PN, B0, H, S, false, k * (k < 0 ? G.InnerCm : G.OuterCm), C, Out, Edge, Hidden); if (O.LengthCm > 0) G.Sections.push_back(O); }
				Fold(P, PN, H, S, C, Out, G);
				Lines(P, PN, B0, H, S, C, Edge, Peak, G);
				Terrace(P, PN, B0, H, S, C, Out, Edge, G);
				FoldEnds(P, PN, B0, H, S, C, Out, Edge, Peak, G);
			}
			SharpBend(P, PN, B0, B0N, Tier, S, C, F, Out, Up, G);
			FoldedFaces(P, B0, S, C, Out, Up, Edge, G);
			EdgeOutline(Tier, S, G);
			Ledges(H, S, G, Peak);
			FindDepartures(P, PN, A, H, S, C, Out, Up, Edge, G);
			return G;
		}

		/**
		 * Straight stretches a viewer in front would see. Rounded forms have none: the outline and every bend across them curve.
		 * Cuts every 0.5 cm, level and upright; where neighbouring cuts bend sharply at nearly the same place, that is one line on
		 * the skin. Where the skin turns out of sight, that is the outline.
		 */
		void Lines(const FPositions& P, const FPositions& N, const FPositions& B0, const std::vector<double>& H, const FSide& S, const FVec3& C, double Edge, double Peak, FRegion& G) const
		{
			struct FPt { double Out, Up, Bend, Wide; };
			struct FTrack { const char* Kind; std::vector<FPt> Pts; int Last; };
			const double Gap = 0.5, Raised = std::max(0.3, 0.1 * Peak), Width = std::max(1.0, G.InnerCm + G.OuterCm); std::vector<FTrack> Done;
			for (const bool bLevel : {true, false})
			{
				std::vector<FTrack> Open; const double From = -(bLevel ? G.LowerCm : G.InnerCm) - 2, To = (bLevel ? G.UpperCm : G.OuterCm) + 2; int Cut = 0;
				for (double At = From; At <= To; At += Gap, ++Cut)
				{
					const FTrace R = Trace(P, N, B0, H, S, bLevel, At, C, FVec3(S.Sign, 0, 0), Edge); const int n = R.Num();
					const auto Point = [&](int i, double Bend, double Wide) { return bLevel ? FPt{(R.X[i] - C.X) * S.Sign, At, Bend, Wide} : FPt{At, R.Y[i] - C.Z, Bend, Wide}; };
					std::vector<std::pair<const char*, FPt>> Found;
					int a = 0, b = n - 1; while (a < n && R.Hs[a] < Raised) ++a; while (b > a && R.Hs[b] < Raised) --b;
					if (b - a > 8)
					{
						// the outline: the furthest point sideways (or up and down), if the skin turns back behind it
						const auto Reach = [&](int i) { return bLevel ? R.X[i] * S.Sign : R.Y[i]; }; int Lo = a, Hi = a; for (int i = a; i <= b; ++i) { if (Reach(i) < Reach(Lo)) Lo = i; if (Reach(i) > Reach(Hi)) Hi = i; }
						if (Hi > a + 2 && Hi < b - 2) Found.push_back({bLevel ? "outer outline" : "upper outline", Point(Hi, 0, 0)});
						if (Lo > a + 2 && Lo < b - 2) Found.push_back({bLevel ? "inner outline" : "lower outline", Point(Lo, 0, 0)});
						for (const double Sg : {1.0, -1.0}) for (int i = 2; i + 2 < n; ++i)
						{
							const auto Added = [&](int k) { return Sg * (R.K[k] - R.K0[k]); }; const double A = Added(i);
							if (A < 6 || Sg * R.K[i] < 4 || A < Added(i - 1) || A <= Added(i + 1)) continue;
							int p = i, q = i; while (p > 0 && Added(p - 1) > 0.5 * A) --p; while (q + 1 < n && Added(q + 1) > 0.5 * A) ++q;
							// facing away from the viewer: not seen as a line
							const double Nf = bLevel ? R.NY[i] : R.NX[i]; if (Nf < 0.1) continue;
							Found.push_back({Sg > 0 ? "crease" : "groove", Point(i, A, (q - p + 1) * R.Step)});
						}
					}
					for (const auto& X : Found)
					{
						FTrack* Best = nullptr; double D = 1.5 * Gap + 0.2;
						for (FTrack& K : Open) if (!std::strcmp(K.Kind, X.first) && K.Last < Cut && Cut - K.Last <= 2) { const FPt& L = K.Pts.back(); const double d = bLevel ? std::fabs(X.second.Out - L.Out) : std::fabs(X.second.Up - L.Up); if (d < D) { D = d; Best = &K; } }
						if (Best) { Best->Pts.push_back(X.second); Best->Last = Cut; } else Open.push_back({X.first, {X.second}, Cut});
					}
				}
				Done.insert(Done.end(), Open.begin(), Open.end());
			}
			std::vector<std::pair<double, double>> Seen; for (const FTrack& K : Done) if (std::strstr(K.Kind, "outline")) for (const FPt& X : K.Pts) Seen.push_back({X.Out, X.Up});
			SeenEdge(Seen, G);
			for (const FTrack& K : Done)
			{
				// longest stretch that strays from its chord by no more than 3% of its length; an arc of a circle that long would stray by three times as much
				const int n = static_cast<int>(K.Pts.size()); FLine Best;
				for (int i = 0; i < n; ++i) for (int j = i + 4; j < n; ++j)
				{
					const FPt &A = K.Pts[i], &B = K.Pts[j]; const double dx = B.Out - A.Out, dy = B.Up - A.Up, L = std::hypot(dx, dy); if (L <= Best.LengthCm) continue;
					double Off = 0, Bend = 0, Wide = 0; for (int k = i; k <= j; ++k) { Off = std::max(Off, std::fabs((K.Pts[k].Out - A.Out) * dy - (K.Pts[k].Up - A.Up) * dx) / L); Bend += K.Pts[k].Bend; Wide += K.Pts[k].Wide; }
					if (Off > 0.03 * L) continue;
					Best.Kind = K.Kind; Best.LengthCm = L; Best.OffCm = Off; Best.FromOutCm = A.Out; Best.FromUpCm = A.Up; Best.ToOutCm = B.Out; Best.ToUpCm = B.Up; Best.BendDegPerCm = Bend / (j - i + 1); Best.WideCm = Wide / (j - i + 1); Best.Share = L / Width;
				}
				if (Best.LengthCm > 3) G.Lines.push_back(Best);
			}
			std::sort(G.Lines.begin(), G.Lines.end(), [](const FLine& A, const FLine& B) { return A.LengthCm > B.LengthCm; });
		}

		/** How much of the edge seen from the front is two straight stretches, and how far it turns between them. Points are (outward, up) from the centre. */
		void SeenEdge(const std::vector<std::pair<double, double>>& Points, FRegion& G) const
		{
			// in order around the centre, starting after the widest gap. Not around the middle of the reach: a form can run on far behind the edge, which puts that middle on or outside it
			std::vector<std::array<double, 3>> Q;
			for (const auto& X : Points) Q.push_back({std::atan2(X.second, X.first), X.first, X.second});
			if (Q.size() < 8) return;
			std::sort(Q.begin(), Q.end()); size_t First = 0; double Widest = Q[0][0] + 2 * 3.14159265358979 - Q.back()[0];
			for (size_t i = 1; i < Q.size(); ++i) if (Q[i][0] - Q[i - 1][0] > Widest) { Widest = Q[i][0] - Q[i - 1][0]; First = i; }
			const auto Apart = [](const std::array<double, 3>& A, const std::array<double, 3>& B) { return std::hypot(A[1] - B[1], A[2] - B[2]); };
			// an edge that runs all the way around has no gap: start at its furthest point, which never lies inside a straight stretch
			if (Apart(Q[First], Q[(First + Q.size() - 1) % Q.size()]) < 3) for (size_t i = 0; i < Q.size(); ++i) if (std::hypot(Q[i][1], Q[i][2]) > std::hypot(Q[First][1], Q[First][2])) First = i;
			std::rotate(Q.begin(), Q.begin() + static_cast<std::ptrdiff_t>(First), Q.end());
			// the longest unbroken run; level and upright cuts both see the corner, so points closer than 0.4 cm count once
			std::vector<std::array<double, 3>> E, Run; double Length = 0, RunLength = 0;
			for (const auto& X : Q)
			{
				const double d = Run.empty() ? 0 : Apart(X, Run.back());
				if (!Run.empty() && d < 0.4) continue;
				if (d > 3) { Run.clear(); RunLength = 0; }
				RunLength += Run.empty() ? 0 : d; Run.push_back(X);
				if (RunLength > Length) { Length = RunLength; E = Run; }
			}
			const int n = static_cast<int>(E.size()); G.SeenEdgeCm = Length; if (n < 8) return;
			// the cuts place each point to about a millimetre; even that out over a neighbour to either side
			const std::vector<std::array<double, 3>> Raw = E; for (int i = 1; i + 1 < n; ++i) for (int k : {1, 2}) E[i][k] = 0.25 * Raw[i - 1][k] + 0.5 * Raw[i][k] + 0.25 * Raw[i + 1][k];
			// longest straight stretch that ends by i, and that starts at i or later
			struct FRun { double L = 0; int A = 0, B = 0; }; std::vector<FRun> Before(static_cast<size_t>(n)), After(static_cast<size_t>(n));
			for (int i = 0; i < n; ++i) for (int j = i + 3; j < n; ++j)
			{
				const double L = Apart(E[i], E[j]), dx = E[j][1] - E[i][1], dy = E[j][2] - E[i][2]; if (L <= Before[j].L && L <= After[i].L) continue;
				double Off = 0; for (int k = i; k <= j; ++k) Off = std::max(Off, std::fabs((E[k][1] - E[i][1]) * dy - (E[k][2] - E[i][2]) * dx) / L);
				if (Off > 0.03 * L) continue;
				if (L > Before[j].L) Before[j] = {L, i, j};
				if (L > After[i].L) After[i] = {L, i, j};
			}
			for (int i = 1; i < n; ++i) if (Before[i - 1].L > Before[i].L) Before[i] = Before[i - 1];
			for (int i = n - 2; i >= 0; --i) if (After[i + 1].L > After[i].L) After[i] = After[i + 1];
			for (int i = 0; i < n; ++i)
			{
				const FRun &A = Before[i], &B = After[i]; if (std::min(A.L, B.L) < 0.2 * Length || A.L + B.L <= G.SeenStraight * Length) continue;
				const double Turn = Degrees(std::atan2(E[B.B][2] - E[B.A][2], E[B.B][1] - E[B.A][1]) - std::atan2(E[A.B][2] - E[A.A][2], E[A.B][1] - E[A.A][1]));
				G.SeenStraight = (A.L + B.L) / Length; G.SeenTurnDeg = std::fabs(std::remainder(Turn, 360.0)); G.SeenCornerOutCm = (E[A.B][1] + E[B.A][1]) / 2; G.SeenCornerUpCm = (E[A.B][2] + E[B.A][2]) / 2;
			}
		}

		/**
		 * How far the form hangs: going down an upright cut from the front, how far the skin climbs again behind the lowest point. Only
		 * upright cuts can tell: a slanted one also climbs where a form merely bulges sideways past its base. The number is taken near
		 * the centre; the cuts further out only show how high the hidden fold reaches.
		 */
		FHidden Hang(const FPositions& P, const FPositions& N, const FPositions& B0, const std::vector<double>& H, const FSide& S, const FVec3& C, const FVec3& Out, double Edge, FRegion& G) const
		{
			const FVec3 Fore(-Out.Y * S.Hand, Out.X * S.Hand, 0); FHidden Hidden;
			for (int k = -4; k <= 4; ++k)
			{
				const FTrace R = Trace(P, N, B0, H, S, false, 0.15 * k * (k < 0 ? G.InnerCm : G.OuterCm), C, Out, Edge); const int n = R.Num(); if (n == 0) continue;
				const double Cx = Dot(C, Fore); int Top = 0; for (int i = 0; i < n; ++i) if (std::hypot(R.X[i] - Cx, R.Y[i] - C.Z) < std::hypot(R.X[Top] - Cx, R.Y[Top] - C.Z)) Top = i;
				int Low = Top, High = Top; double Climb = 0; for (int i = Top; i >= 0; --i) { if (R.RawY[i] < R.RawY[Low]) Low = i; if (R.RawY[i] - R.RawY[Low] > Climb) { Climb = R.RawY[i] - R.RawY[Low]; High = i; } }
				if (Climb <= 0.05) continue; // less is within what the resampling can tell
				if (std::abs(k) <= 2) G.HangCm = std::max(G.HangCm, Climb);
				if (k <= 0) Hidden.InnerCm = std::max(Hidden.InnerCm, R.RawY[High] - C.Z);
				if (k >= 0) Hidden.OuterCm = std::max(Hidden.OuterCm, R.RawY[High] - C.Z);
			}
			return Hidden;
		}

		/**
		 * A second level on the underside: from the centre down, the skin should curve evenly into the fold. Here it curves, flattens,
		 * and curves again well before the fold, which reads as a line along the bottom. Cuts fan out downward from the centre, from
		 * 20 deg inward to 40 deg outward, square to the way the form faces: straight ahead they would run past the fold of a form
		 * that faces sideways.
		 * A form that hangs passes under before it reaches its fold. The turn that carries the skin under is the lower edge of the form,
		 * not a second level, and nothing beyond it is seen: there only the skin between the marker and that turn is searched.
		 */
		void Terrace(const FPositions& P, const FPositions& N, const FPositions& B0, const std::vector<double>& H, const FSide& S, const FVec3& C, const FVec3& Out, double Edge, FRegion& G) const
		{
			const FVec3 Fore(-Out.Y * S.Hand, Out.X * S.Hand, 0); std::vector<double> Up, Away, Flat, Second; int Cuts = 0; // Flat: the least bend between the two, and Second: the second bend itself, in each cut that has one
			for (int a = -20; a <= 40; a += 5)
			{
				++Cuts; const double r = a / Degrees(1.0); const FVec3 Z(0, 0, 1), Rise = Z * std::cos(r) - Out * std::sin(r), Plane = Out * std::cos(r) + Z * std::sin(r);
				const FTrace R = Trace(P, N, B0, H, S, Plane, Fore, Rise, Rise, Dot(C, Plane), Edge); const int n = R.Num(); if (n == 0) continue;
				// this cut from the centre (Top) down to the fold, the tightest inward bend below it
				const double Cx = Dot(C, Fore), Cy = Dot(C, Rise); int Top = 0; for (int i = 0; i < n; ++i) if (std::hypot(R.X[i] - Cx, R.Y[i] - Cy) < std::hypot(R.X[Top] - Cx, R.Y[Top] - Cy)) Top = i;
				int Fd = Top; for (int i = 2; i < Top; ++i) if (R.K[i] < R.K[Fd]) Fd = i;
				if (Fd == Top || R.K[Fd] > -5) continue;
				// does the skin pass under, or come within 5 deg of straight down? Then search from where that turn begins, going up: where the skin
				// bends less than half as much as at the tightest point of the turn. A bend that faces less than 65 deg down is in view, and is not part
				// of the turn if the skin bends less than half as much somewhere between the two. The main curve must then show below the skin that was
				// bridged under the marker, whose own rounding is not the form's. Without such a place the skin goes under in one long curve,
				// not in a turn of its own, and is searched like any other
				int From = Fd, To = Top; const double Under = 85.0; double Usual = 0; // the bend from the centre to where the skin faces furthest down, on average
				{
					std::vector<double> Down(Top + 1); Down[Top] = Degrees(std::atan2(-R.NY[Top], R.NX[Top])); double Most = Down[Top]; int Last = Top;
					for (int i = Top - 1; i >= Fd; --i) { Down[i] = Down[i + 1] + 0.5 * R.Step * (R.K[i] + R.K[i + 1]); if (Down[i] > Most) { Most = Down[i]; Last = i; } }
					if (Last < Top) Usual = (Most - Down[Top]) / ((Top - Last) * R.Step);
					if (Most >= Under)
					{
						const int Below = std::max(Fd, Top - (G.bHasMarker ? static_cast<int>(1.7 * I.MarkerRadiusCm / R.Step) : 0));
						int Turn = Top; while (Turn > Fd && Down[Turn] < std::min(Most, 90.0)) --Turn;
						int InView = -1; double Rim = R.K[Turn];
						for (double Tight = Rim; Turn < Below && R.K[Turn] >= 0.5 * Tight; ++Turn)
						{
							Tight = std::max(Tight, R.K[Turn]); Rim = std::min(Rim, R.K[Turn]); if (InView < 0 && Down[Turn] < 65) InView = Turn;
							if (InView >= 0 && R.K[Turn] > 2 * Rim) { Turn = InView; break; }
						}
						if (Turn < Below) { From = Turn; To = Below; }
					}
				}
				// the clearest second bend: up from the fold it must rise to a peak, drop again, and rise into the main curve. In between the skin must go
				// nearly flat, against its usual bend or against the second bend: a form that hangs also rounds at the centre and again at its rim, but never flattens between
				double Best = 0, Between = 0; int At = -1;
				for (int i = From + 1; i < To; ++i)
				{
					if (R.K[i] <= 0 || R.K[i] < R.K[i - 1] || R.K[i] <= R.K[i + 1]) continue; // a bend outward
					double Low = R.K[i], Rises = 0, Dip = Low; for (int j = i; j <= To; ++j) { if (Rises < 0.7) Dip = std::min(Dip, R.K[j]); if (R.K[j] > R.K[i]) { Rises = std::max(Rises, R.K[j] - Low); break; } Low = std::min(Low, R.K[j]); Rises = std::max(Rises, R.K[j] - Low); }
					const double Clear = std::min(R.K[i] - Low, Rises); if ((Low < 0.55 * Usual || Low < 0.4 * R.K[i]) && Clear > Best) { Best = Clear; At = i; Between = Dip; } // Dip: up to where the main curve starts, not a dip beyond it
				}
				if (Best < 0.7 || (At - Fd) * R.Step < 1.0 || At - From > Top - At) continue; // in the half nearer the lower end of the skin searched: the fold, or the turn that hides it
				Up.push_back(Dot(C, Plane) * Plane.Z + R.Y[At] * Rise.Z - C.Z); Away.push_back((At - Fd) * R.Step); Flat.push_back(Between); Second.push_back(R.K[At]);
			}
			// where the skin between typically dips inward and then bends only weakly, the front runs through a hollow into the fold: the hollow is
			// what shows, not a level. A strong bend after the dip is the edge of a raised shelf
			std::sort(Flat.begin(), Flat.end()); std::sort(Second.begin(), Second.end());
			if (!Flat.empty() && Flat[Flat.size() / 2] < -2 && Second[Second.size() / 2] < 8) return;
			G.TerraceShare = static_cast<double>(Up.size()) / Cuts; if (Up.empty()) return;
			std::sort(Up.begin(), Up.end()); std::sort(Away.begin(), Away.end()); G.TerraceUpCm = Up[Up.size() / 2]; G.TerraceFoldCm = Away[Away.size() / 2];
		}

		/**
		 * Follows the fold under the form toward both ends, in upright cuts square to the reference every 0.25 cm. A natural fold rises and
		 * runs out toward its ends. Where it drops instead, the front of the form comes around and joins the surface across it, like a web.
		 * In each cut the fold is the end of the opening behind a hanging part or, without one, the tightest inward bend below the front.
		 */
		void FoldEnds(const FPositions& P, const FPositions& N, const FPositions& B0, const std::vector<double>& H, const FSide& S, const FVec3& C, const FVec3& Out, double Edge, double Peak, FRegion& G) const
		{
			const auto Read = [&](const FTrace& R, FFoldCut& O, const double* Last)
			{
				const int n = R.Num(); if (n == 0) return false;
				if (*std::max_element(R.Hs.begin(), R.Hs.end()) < std::max(0.3, 0.1 * Peak)) return false; // the form has ended
				int Top = 0; for (int i = 0; i < n; ++i) if (R.RawX[i] > R.RawX[Top] && R.Hs[i] > Edge) Top = i;
				int Low = Top, High = Top, Foot = Top; double Climb = 0; for (int i = Top; i >= 0; --i) { if (R.RawY[i] < R.RawY[Low]) Low = i; if (R.RawY[i] - R.RawY[Low] > Climb) { Climb = R.RawY[i] - R.RawY[Low]; High = i; Foot = Low; } }
				if (Climb > 0.1)
				{
					O.UpCm = R.RawY[High] - C.Z; O.P.X = R.RawX[High]; O.DepthCm = Climb; const double Half = R.RawY[High] - 0.5 * Climb; int a = High, b = High;
					while (a < Foot && R.RawY[a] > Half) ++a;
					while (b > 0 && R.RawY[b] > Half) --b;
					O.GapMm = R.RawY[b] <= Half ? 10 * std::max(0.0, R.RawX[a] - R.RawX[b]) : 0.0; return true;
				}
				int Fd = Top; for (int i = 2; i < Top; ++i) if (R.K[i] < R.K[Fd]) Fd = i;
				if (Fd == Top || R.K[Fd] > -5) return false;
				// a soft fold can be two bends that take turns being the tightest: stay with the one the cut before was on
				if (Last && std::fabs(R.RawY[Fd] - C.Z - *Last) > 1.0) { int Same = -1; for (int i = 2; i < Top; ++i) if (R.K[i] < -5 && R.K[i] < 0.5 * R.K[Fd] && R.K[i] <= R.K[i - 1] && R.K[i] <= R.K[i + 1] && std::fabs(R.RawY[i] - C.Z - *Last) <= 1.0 && (Same < 0 || R.K[i] < R.K[Same])) Same = i; if (Same >= 0) Fd = Same; }
				O.UpCm = R.RawY[Fd] - C.Z; O.P.X = R.RawX[Fd]; return true;
			};
			const auto Square = [&](const FVec3& p, const FVec3& Along, FFoldCut& O, const double* Last) { const FVec3 Fore = Unit(FVec3(-Along.Y * S.Hand, Along.X * S.Hand, 0)), Z(0, 0, 1); if (!Read(Trace(P, N, B0, H, S, Along, Fore, Z, Z, Dot(p, Along), Edge), O, Last)) return false; O.P = Along * Dot(p, Along) + Fore * O.P.X + Z * (O.UpCm + C.Z); return true; };
			FFoldCut Mid; if (!Square(C, Out, Mid, nullptr)) return;
			// the outline of the reference at the height of the fold: the one that passes behind the centre
			std::vector<FVec3> L; double Near2 = 1e18; size_t At = 0; const FVec3 Q(C.X, C.Y, C.Z + Mid.UpCm);
			for (const auto& X : Detail::Cut(B0, N, B0, H, T, FVec3(0, 0, 1), Q.Z + 1e-5)) for (size_t i = 0; i < X.size(); ++i) { const double d = Length(X[i].P - Q); if (d < Near2) { Near2 = d; At = i; L.clear(); for (const auto& p : X) L.push_back(p.P); } }
			if (L.size() < 5) return;
			if (Length(L.front() - L.back()) < 1e-9) { L.pop_back(); const size_t m = L.size(), Half = m / 2; std::rotate(L.begin(), L.begin() + static_cast<std::ptrdiff_t>((At + Half) % m), L.end()); At = m - Half; }
			{ const size_t a = At > 0 ? At - 1 : 0, b = std::min(L.size() - 1, At + 1); if (Dot(L[b] - L[a], Out) < 0) { std::reverse(L.begin(), L.end()); At = L.size() - 1 - At; } }
			std::vector<double> s(L.size(), 0.0); for (size_t i = 1; i < L.size(); ++i) s[i] = s[i - 1] + Length(L[i] - L[i - 1]);
			const auto On = [&](double d) { d = std::min(s.back(), std::max(0.0, d)); size_t i = 1; while (i + 1 < s.size() && s[i] < d) ++i; const double w = s[i] > s[i - 1] ? (d - s[i - 1]) / (s[i] - s[i - 1]) : 0; return L[i - 1] + (L[i] - L[i - 1]) * w; };
			const auto Tangent = [&](double d) { const FVec3 t = On(d + 1.5) - On(d - 1.5); return Unit(FVec3(t.X, t.Y, 0)); };
			const double Gap = 0.25, From = s[At]; std::vector<FFoldCut> Ends[2]; const FVec3 Ahead = Tangent(From);
			// the middle cut is square to the way the form faces. Where that is far from square to the reference it meets the fold at another place, so start from the first cut's own height
			double Start = Mid.UpCm; { FFoldCut O; if (Square(On(From), Ahead, O, &Start) && std::fabs(O.UpCm - Start) > 2.0) Start = O.UpCm; }
			for (int e : {0, 1})
			{
				double Last = Start; int Missed = 0;
				for (int k = e; k < 120 && Missed < 3; ++k)
				{
					const double d = From + (e ? k : -k) * Gap; if (d < 0 || d > s.back()) break;
					const FVec3 p = On(d), t = Tangent(d); if ((!S.bMiddle && p.X * S.Sign < 0.5) || Dot(t, Ahead) < -0.2) break;
					FFoldCut O; if (!Square(p, t, O, &Last) || std::fabs(O.UpCm - Last) > 2.0) { ++Missed; continue; }
					Missed = 0; Last = O.UpCm; O.AlongCm = d - From; Ends[e].push_back(O);
				}
			}
			G.FoldLine.assign(Ends[0].rbegin(), Ends[0].rend()); G.FoldLine.insert(G.FoldLine.end(), Ends[1].begin(), Ends[1].end());
			if (Ends[0].size() < 6 || Ends[1].size() < 6) { G.FoldLine.clear(); return; }
			const auto Middle = [](std::vector<double> V) { std::sort(V.begin(), V.end()); return V[V.size() / 2]; };
			std::vector<double> M, W; const double In = 0.3 * G.FoldLine.front().AlongCm, Ou = 0.3 * G.FoldLine.back().AlongCm;
			for (const FFoldCut& O : G.FoldLine) { if (O.AlongCm >= In && O.AlongCm <= Ou) M.push_back(O.UpCm); if (O.DepthCm > 0.5 && O.GapMm > 0) W.push_back(O.GapMm); G.ChannelDeepCm = std::max(G.ChannelDeepCm, O.DepthCm); }
			if (!W.empty()) G.ChannelGapMm = Middle(W);
			G.FoldMidCm = Middle(M); const auto End = [&](const std::vector<FFoldCut>& V) { const size_t n = V.size(); return Middle({V[n - 1].UpCm, V[n - 2].UpCm, V[n - 3].UpCm}) - G.FoldMidCm; };
			G.bHasFoldEnds = true; G.FoldInnerCm = End(Ends[0]); G.FoldOuterCm = End(Ends[1]);
			double High = -1e18; for (size_t i = 0; i + 2 < Ends[0].size(); ++i) High = std::max(High, Middle({Ends[0][i].UpCm, Ends[0][i + 1].UpCm, Ends[0][i + 2].UpCm}));
			G.FoldInnerDropCm = High - G.FoldMidCm - G.FoldInnerCm;
		}

		/**
		 * The skin between a pair of forms: off the reference at the height of their folds. The number is only as good as the reference: it
		 * should be the surface without the forms (a flat one, not a smaller size, which may have a bridge of its own). Both outlines are read where a viewer facing the pair sees them.
		 * The least of three places across the middle: a strip that joins the forms raises them all, forms that merely come close leave a gap between them.
		 */
		void Bridge(const FPositions& Tier, std::vector<FRegion>& Pair) const
		{
			if (Pair.size() != 2 || !Pair[0].bHasFoldEnds || !Pair[1].bHasFoldEnds) return;
			const double Z = 0.5 * (Pair[0].CentreUpCm + Pair[0].FoldMidCm + Pair[1].CentreUpCm + Pair[1].FoldMidCm), Front = std::cos(Pair[0].FacingOutDeg / Degrees(1)) + std::cos(Pair[1].FacingOutDeg / Degrees(1)) < 0 ? -1.0 : 1.0;
			const std::vector<double> Still(Ref.size(), 0.0);
			const auto Level = [&](const FPositions& X)
			{
				std::array<double, 3> Y; Y.fill(-1e18);
				for (const auto& L : Detail::Cut(X, RefN, X, Still, T, FVec3(0, 0, 1), Z + 1e-5)) for (size_t i = 1; i < L.size(); ++i) for (int k = 0; k < 3; ++k)
				{
					const FVec3 &a = L[i - 1].P, &b = L[i].P; const double x = 0.3 * k - 0.3 + 1e-6; if ((a.X > x) == (b.X > x)) continue;
					Y[k] = std::max(Y[k], Front * (a.Y + (b.Y - a.Y) * (x - a.X) / (b.X - a.X)));
				}
				return Y;
			};
			const auto Now = Level(Tier), Was = Level(Ref); double Least = 1e18; for (int k = 0; k < 3; ++k) if (Now[k] > -1e17 && Was[k] > -1e17) Least = std::min(Least, Now[k] - Was[k]);
			if (Least < 1e17) for (FRegion& G : Pair) { G.bHasBridge = true; G.BridgeCm = Least; }
		}

		/**
		 * The sharpest outward turn on skin in view, and the sharpest inward one away from the fold under the form. Around each point the change of the normal is fitted over the connected skin within
		 * 0.5 cm, on the mesh itself: the outlines above are evened out over 0.5 cm, which rounds a sharp turn. What the reference already
		 * bends there is taken off. Left out: the marker's relief, and skin the morph hardly moves, so a soft or low stop does not count. A stop that stands off as a high step does: its rim is a sharp edge in view, besides the edge note.
		 * An inward crease can lie on the still skin itself, where a bulge pushes up against it, so there still skin beside moved skin counts too.
		 */
		void SharpBend(const FPositions& P, const FPositions& N, const FPositions& B0, const FPositions& B0N, const FPositions& Tier, const FSide& S, const FVec3& C, const FVec3& F, const FVec3& Out, const FVec3& Up, FRegion& G) const
		{
			const double R = 0.5, Moves = std::min(0.4, 0.25 * G.MoveCm); if (Moves < 0.05) return;
			std::vector<std::vector<int>> Around(P.size()); for (size_t t = 0; t < T.size(); ++t) for (int v : T[t]) Around[v].push_back(static_cast<int>(t));
			std::vector<int> Seen(T.size(), -1); int Round = 0; std::vector<int> Stack;
			struct FBend { double Deg = 0, In = 0, Part[3] = {}; FVec3 U, V; double Across(const FVec3& d) const { const double u = Dot(d, U), v = Dot(d, V), l = u * u + v * v; return l > 0 ? (Part[0] * u * u + 2 * Part[1] * u * v + Part[2] * v * v) / l : 0; } };
			// the outward turn in degrees per cm around a point on the edge a-b (or on a vertex: a == b): the largest, and across any line
			const auto Turn = [&](const FPositions& X, const FPositions& Xn, int a, int b)
			{
				const FVec3 p = (X[a] + X[b]) * 0.5, n = Unit(Xn[a] + Xn[b]), U = Unit(Cross(n, std::fabs(n.Z) < 0.9 ? FVec3(0, 0, 1) : FVec3(1, 0, 0))), V = Cross(n, U); ++Round; Stack.clear();
				const auto Add = [&](int v) { for (int t : Around[v]) if (Seen[t] != Round) { Seen[t] = Round; Stack.push_back(t); } }; Add(a);
				double W = 0, m[4] = {}, xx[3] = {}, xk[4] = {}; int Count = 0;
				while (!Stack.empty())
				{
					const FTri t = T[Stack.back()]; Stack.pop_back(); const FVec3 &A = X[t[0]], &B = X[t[1]], &D = X[t[2]]; bool bIn = false;
					const double Longest = std::max(Length(B - A), std::max(Length(D - B), Length(A - D))), Area = Length(Cross(B - A, D - A)); const int K = std::min(12, std::max(2, static_cast<int>(std::ceil(Longest / 0.08))));
					for (int i = 0; i < K; ++i) for (int j = 0; j < K - i; ++j)
					{
						const double u = (i + 1.0 / 3) / K, v = (j + 1.0 / 3) / K; const FVec3 d = A + (B - A) * u + (D - A) * v - p; if (Dot(d, d) > R * R) continue;
						bIn = true; const FVec3 q = Xn[t[0]] * (1 - u - v) + Xn[t[1]] * u + Xn[t[2]] * v; const double w = Area / (K * K), z = Dot(q, n), k0 = std::atan2(Dot(q, U), z), k1 = std::atan2(Dot(q, V), z), x0 = Dot(d, U), x1 = Dot(d, V);
						W += w; m[0] += w * x0; m[1] += w * x1; m[2] += w * k0; m[3] += w * k1; xx[0] += w * x0 * x0; xx[1] += w * x0 * x1; xx[2] += w * x1 * x1; xk[0] += w * x0 * k0; xk[1] += w * x0 * k1; xk[2] += w * x1 * k0; xk[3] += w * x1 * k1; ++Count;
					}
					if (bIn) for (int v : t) Add(v);
				}
				if (Count < 12 || W <= 0) return FBend();
				for (double& q : m) q /= W;
				const double a0 = xx[0] / W - m[0] * m[0], a1 = xx[1] / W - m[0] * m[1], a2 = xx[2] / W - m[1] * m[1], Det = a0 * a2 - a1 * a1;
				if (0.5 * (a0 + a2) - std::sqrt(0.25 * (a0 - a2) * (a0 - a2) + a1 * a1) < 0.0625 * R * R) return FBend(); // too narrow a strip to tell
				const double c00 = xk[0] / W - m[0] * m[2], c01 = xk[1] / W - m[0] * m[3], c10 = xk[2] / W - m[1] * m[2], c11 = xk[3] / W - m[1] * m[3];
				const double g00 = (a2 * c00 - a1 * c10) / Det, g01 = 0.5 * ((a2 * c01 - a1 * c11) + (a0 * c10 - a1 * c00)) / Det, g11 = (a0 * c11 - a1 * c01) / Det;
				FBend O; O.Deg = Degrees(0.5 * (g00 + g11) + std::sqrt(0.25 * (g00 - g11) * (g00 - g11) + g01 * g01)); O.In = O.Deg - Degrees(g00 + g11); O.Part[0] = Degrees(g00); O.Part[1] = Degrees(g01); O.Part[2] = Degrees(g11); O.U = U; O.V = V; return O;
			};
			const auto Counts = [&](int v) { return RefA[v] > 0 && (S.bMiddle || Ref[v].X * S.Sign > 0) && Length(Tier[v] - Ref[v]) > Moves && (!G.bHasMarker || Length(P[v] - C) > 1.2 * I.MarkerRadiusCm); };
			struct FTurn { double Deg, Was; int A, B; FVec3 P; FBend Bend; }; std::vector<FTurn> Found, Inward;
			std::vector<char> Moving(P.size(), 0), Beside(P.size(), 0); for (size_t v = 0; v < P.size(); ++v) Moving[v] = Counts(static_cast<int>(v));
			for (const FTri& t : T) if (Moving[t[0]] || Moving[t[1]] || Moving[t[2]]) for (int v : t) Beside[v] = RefA[v] > 0 && (S.bMiddle || Ref[v].X * S.Sign > 0) && (!G.bHasMarker || Length(P[v] - C) > 1.2 * I.MarkerRadiusCm);
			const auto Take = [&](int a, int b)
			{
				const FVec3 p = (P[a] + P[b]) * 0.5; const bool bOut = Moving[a] && Moving[b], bIn = AwayFromFold(p, C, S, G); if (!bOut && !bIn) return;
				const FBend D = Turn(P, N, a, b), W = D.Deg > 0 || D.In > 0 ? Turn(B0, B0N, a, b) : FBend(); const double Was = std::max(0.0, W.Deg), WasIn = std::max(0.0, W.In);
				if (bOut) Found.push_back({std::min(std::max(D.Deg - Was, 0.0), 180.0), Was, a, b, p, D});
				if (bIn) Inward.push_back({std::min(std::max(D.In - WasIn, 0.0), 180.0), WasIn, a, b, p, D});
			};
			for (int v = 0; v < static_cast<int>(P.size()); ++v) if (Beside[v]) Take(v, v);
			for (const FTri& t : T) for (int k = 0; k < 3; ++k) { const int a = t[k], b = t[(k + 1) % 3]; if (a < b && Beside[a] && Beside[b] && Length(P[a] - P[b]) > 0.2) Take(a, b); }
			// in view: from some direction a person would look from, nothing stands before it
			const auto InView = [&](const FVec3& p, const FVec3& n)
			{
				const FVec3 Fl = Unit(FVec3(F.X, F.Y, 0)), Side(Fl.Y, -Fl.X, 0);
				for (int Yaw = -60; Yaw <= 60; Yaw += 30) for (int Rise : {0, -20, 15})
				{
					const double y = Yaw / Degrees(1), r = Rise / Degrees(1); const FVec3 d = (Fl * std::cos(y) + Side * std::sin(y)) * std::cos(r) + FVec3(0, 0, std::sin(r)); if (Dot(d, n) < 0.1) continue;
					const FVec3 o = p + n * 0.02 + d * 0.03; bool bFree = true;
					for (const FTri& t : T)
					{
						const FVec3 e1 = P[t[1]] - P[t[0]], e2 = P[t[2]] - P[t[0]], h = Cross(d, e2); const double D = Dot(e1, h); if (std::fabs(D) < 1e-12) continue;
						const FVec3 q = o - P[t[0]]; const double u = Dot(q, h) / D; if (u < 0 || u > 1) continue;
						const FVec3 c = Cross(q, e1); const double v = Dot(d, c) / D; if (v < 0 || u + v > 1 || Dot(e2, c) / D < 1e-3) continue;
						bFree = false; break;
					}
					if (bFree) return true;
				}
				return false;
			};
			// a bend that shows is a line, so it must hold a little further along that line as well, turning the same way: one odd point, or another bend beside it, is not enough
			const auto Sharpest = [&](std::vector<FTurn>& List, double Way, double& Deg, double& OutCm, double& UpCm)
			{
				std::sort(List.begin(), List.end(), [](const FTurn& X, const FTurn& Y) { return X.Deg > Y.Deg; });
				for (const FTurn& X : List)
				{
					if (X.Deg <= Deg) break;
					bool bNear = false; double Along = -1; const FBend& K = X.Bend; const double g = 0.5 * std::atan2(2 * Way * K.Part[1], Way * (K.Part[0] - K.Part[2])); const FVec3 Across = K.U * std::cos(g) + K.V * std::sin(g), Line = K.V * std::cos(g) - K.U * std::sin(g);
					for (const FTurn& Y : List) { const FVec3 e = Y.P - X.P; const double d = Length(e); if (d <= 0.5 || d >= 1.0) continue; bNear = true; if (std::fabs(Dot(e, Line)) > 0.7 * d) Along = std::max(Along, std::min(180.0, std::max(0.0, Way * Y.Bend.Across(Across) - Y.Was))); }
					if (bNear && Along < 0) continue; // measured beside the bend, but not along it: nothing says it goes on
					const double Holds = bNear ? std::min(X.Deg, Along) : X.Deg; // no other place that near: the mesh is too coarse to ask
					if (Holds <= Deg || !InView(X.P, Unit(N[X.A] + N[X.B]))) continue;
					Deg = Holds; OutCm = Dot(X.P - C, Out); UpCm = Dot(X.P - C, Up);
				}
			};
			Sharpest(Found, 1, G.SharpBendDeg, G.SharpBendOutCm, G.SharpBendUpCm);
			Sharpest(Inward, -1, G.CreaseDeg, G.CreaseOutCm, G.CreaseUpCm);
		}

		/** Not at the fold under the form, nor in the groove between a pair: both turn inward by nature. Where the fold was not found, all skin below the centre may be it. */
		bool AwayFromFold(const FVec3& p, const FVec3& C, const FSide& S, const FRegion& G, bool bAskFold = true) const
		{
			if (Sides.size() > 1 && p.X * S.Sign < 1.0) return false;
			if (G.FoldLine.empty()) return !bAskFold || p.Z > C.Z;
			for (const FFoldCut& X : G.FoldLine) if (Length(p - X.P) < 1.5) return false;
			return true;
		}

		/** Faces turned over against the skin around them: a pinch too small for the fits above, which even it out. Faces that already were on the reference don't count. */
		void FoldedFaces(const FPositions& P, const FPositions& B0, const FSide& S, const FVec3& C, const FVec3& Out, const FVec3& Up, double Edge, FRegion& G) const
		{
			const auto Normal = [&](const FPositions& X, size_t t) { return Cross(X[T[t][1]] - X[T[t][0]], X[T[t][2]] - X[T[t][0]]); };
			std::vector<std::vector<int>> Around(P.size()); for (size_t t = 0; t < T.size(); ++t) for (int v : T[t]) Around[v].push_back(static_cast<int>(t));
			const auto Over = [&](const FPositions& X, size_t t)
			{
				const FVec3 n = Normal(X, t); FVec3 Sum; std::vector<int> Done; for (int v : T[t]) for (int o : Around[v]) if (o != static_cast<int>(t) && std::find(Done.begin(), Done.end(), o) == Done.end()) { Done.push_back(o); Sum = Sum + Normal(X, o); }
				return Length(n) > 1e-6 && Dot(n, Sum) < 0;
			};
			double Most = 0;
			for (size_t t = 0; t < T.size(); ++t)
			{
				const FVec3 p = (P[T[t][0]] + P[T[t][1]] + P[T[t][2]]) * (1.0 / 3); double Moved = 0; bool bMine = true; for (int v : T[t]) { Moved = std::max(Moved, Length(P[v] - B0[v])); bMine &= RefA[v] > 0 && (S.bMiddle || Ref[v].X * S.Sign > 0); }
				if (!bMine || Moved < Edge || !Over(P, t) || Over(B0, t) || !AwayFromFold(p, C, S, G, false)) continue; // a smooth fold turns no face over, so without a known fold all skin is searched
				++G.FoldedFaces; const double a = Length(Normal(P, t)); if (a > Most) { Most = a; G.FoldedOutCm = Dot(p - C, Out); G.FoldedUpCm = Dot(p - C, Up); }
			}
		}

		/** Sharpest inward turn below the centre: angle between the skin 0.5 cm to either side, along the upright outline through the centre. */
		void Fold(const FPositions& P, const FPositions& N, const std::vector<double>& H, const FSide& S, const FVec3& C, const FVec3& Side, FRegion& G) const
		{
			for (const auto& L : Detail::Cut(P, N, P, H, T, Side, Dot(C, Side) + 1e-5))
			{
				std::vector<double> s(L.size(), 0.0); for (size_t i = 1; i < L.size(); ++i) s[i] = s[i - 1] + Length(L[i].P - L[i - 1].P);
				for (size_t i = 1; i + 1 < L.size(); ++i)
				{
					if (L[i].P.Z > C.Z || L[i].P.Z < C.Z - G.LowerCm - 3 || L[i].P.Y < C.Y - 25 || (S.bMiddle ? false : L[i].P.X * S.Sign < 0)) continue;
					size_t a = i, b = i; while (a > 0 && s[i] - s[a] < 0.7) --a; while (b + 1 < L.size() && s[b] - s[i] < 0.7) ++b;
					const FVec3 na = Unit(L[a].N), nb = Unit(L[b].N); const double Turn = Degrees(std::acos(std::max(-1.0, std::min(1.0, Dot(na, nb)))));
					if (Dot(nb - na, L[b].P - L[a].P) < 0 && Turn > G.FoldDeg) { G.FoldDeg = Turn; G.FoldDownCm = C.Z - L[i].P.Z; }
				}
			}
		}

		/** Does the morph leave a line where it stops? After morph_outline in PhysicsDirector's BuildNaturalShape.py. */
		void EdgeOutline(const FPositions& Tier, const FSide& S, FRegion& G) const
		{
			FVec3 M; double W = 0; for (int v : Near) if ((S.bMiddle || Ref[v].X * S.Sign > 0) && Length(Tier[v] - Ref[v]) > I.MovedCm) { M = M + Ref[v]; ++W; }
			if (W < 1) return;
			M = M * (1.0 / W);
			for (const FTri& t : T)
			{
				int k = 0; for (int v : t) k += Length(Tier[v] - Ref[v]) > I.MovedCm; if (k == 0 || k == 3) continue;
				const FVec3 c = (Ref[t[0]] + Ref[t[1]] + Ref[t[2]]) * (1.0 / 3); if (!S.bMiddle && c.X * S.Sign <= 0) continue;
				const double o = (c.X - M.X) * S.Sign, u = c.Z - M.Z; if (std::fabs(Degrees(std::atan2(o, -u))) < 60) continue; // the lower side is where a natural fold belongs
				const FVec3 a = Unit(Cross(Ref[t[1]] - Ref[t[0]], Ref[t[2]] - Ref[t[0]])), b = Unit(Cross(Tier[t[1]] - Tier[t[0]], Tier[t[2]] - Tier[t[0]])); const double Slope = Degrees(std::acos(std::max(-1.0, std::min(1.0, Dot(a, b)))));
				double Step = 0; for (int v : t) Step = std::max(Step, 10 * std::fabs(Dot(Tier[v] - Ref[v], a)));
				if (Slope > G.EdgeSlopeDeg) { G.EdgeSlopeDeg = Slope; G.EdgeStepMm = Step; G.EdgeWhere = Detail::Where(o, u, S.Sign > 0, S.bMiddle); }
			}
		}

		/** A shelf inside the region: going from the edge to the middle, the skin rises, levels off while still raised, then rises again. */
		void Ledges(const std::vector<double>& H, const FSide& S, FRegion& G, double Peak) const
		{
			FVec3 C; double W = 0; for (int v : Near) if ((S.bMiddle || Ref[v].X * S.Sign > 0) && H[v] > 0.6 * Peak) { C = C + Ref[v]; ++W; } if (W < 1) return; C = C * (1.0 / W);
			FVec3 F; for (int v : Near) if ((S.bMiddle || Ref[v].X * S.Sign > 0) && H[v] > 0.6 * Peak) F = F + RefN[v]; F = Unit(F);
			const FVec3 O = Unit(Cross(F, FVec3(0, 0, 1)) * (Cross(F, FVec3(0, 0, 1)).X * S.Sign > 0 ? 1.0 : -1.0)), U = Unit(FVec3(0, 0, 1) - F * F.Z);
			const Detail::FGrid Grid(Ref, Near, 1.0); int With = 0, Total = 0; const double Dr = 0.25;
			for (int a = 0; a < 36; ++a)
			{
				if (a > 12 && a < 24) continue; // below: the natural fold
				const double An = a * 0.17453292519943; std::vector<double> h; FVec3 q = C; const FVec3 D0 = O * std::sin(An) + U * std::cos(An);
				for (int r = 0; r < 80; ++r)
				{
					double s = 0, w = 0; FVec3 n, m; Grid.Near(q, 1.2, [&](int v, double d2) { const double k = RefA[v] * std::exp(-d2 / (2 * 0.36)); s += k * H[v]; w += k; n = n + RefN[v] * k; m = m + Ref[v] * k; });
					if (w <= 0) break;
					h.push_back(s / w); n = Unit(n); m = m * (1.0 / w); q = q - n * Dot(q - m, n); FVec3 d = D0 - n * Dot(D0, n); q = q + Unit(d) * Dr; if (!S.bMiddle && q.X * S.Sign < 0) break;
				}
				const int n = static_cast<int>(h.size()); if (n < 12) continue; ++Total; std::vector<double> g(n, 0.0); for (int i = 2; i + 2 < n; ++i) g[i] = Degrees(std::atan((h[i - 2] - h[i + 2]) / (4 * Dr)));
				double Bst = 0; int AtR = 0;
				for (int i = 4; i + 4 < n; ++i) { if (h[i] < 0.08) continue; double In = 0, Ou = 0; for (int j = 2; j < i; ++j) In = std::max(In, g[j]); for (int j = i + 1; j < n; ++j) Ou = std::max(Ou, g[j]); const double v = std::min(In, Ou) - std::max(0.0, g[i]); if (v > Bst) { Bst = v; AtR = i; } }
				if (Bst > I.Limits.LedgeDeg) ++With;
				if (Bst > G.LedgeDeg) { G.LedgeDeg = Bst; G.LedgeWhere = Detail::Where(AtR * Dr * std::sin(An), AtR * Dr * std::cos(An), S.Sign > 0, S.bMiddle); }
			}
			G.LedgeShare = Total ? static_cast<double>(With) / Total : 0.0;
		}

		/** Bumps and dents at 1 to 3 cm: the surface minus itself smoothed, corrected so that evenly rounded skin gives zero. */
		void FindDepartures(const FPositions& P, const FPositions& N, const std::vector<double>& A, const std::vector<double>& H, const FSide& S, const FVec3& C, const FVec3& Out, const FVec3& Up, double Edge, FRegion& G) const
		{
			const double Sg = 1.5, R = 2.5 * Sg; std::vector<int> Mine; for (int v : Near) if ((S.bMiddle || Ref[v].X * S.Sign > -5) && Length(P[v] - C) < 40) Mine.push_back(v);
			const Detail::FGrid Grid(P, Mine, 1.5); FPositions D1(P.size()), D2(P.size());
			const auto Residual = [&](const FPositions& X, FPositions& O) { for (int v : Mine) { FVec3 s; double w = 0; Grid.Near(P[v], R, [&](int j, double d2) { const double c = Dot(N[v], N[j]); if (c <= 0) return; const double k = A[j] * c * std::exp(-d2 / (2 * Sg * Sg)); s = s + X[j] * k; w += k; }); O[v] = w > 0 ? X[v] - s * (1.0 / w) : FVec3(); } };
			Residual(P, D1); Residual(D1, D2); std::vector<double> V(P.size(), 0.0); for (int v : Mine) V[v] = 10 * Dot(D2[v], N[v]);
			// a groove on the midline between two sides belongs to neither. Its points lie a hair to one side or the other, so both sides take them in, to claim the skin around them, and leave them out of the report
			const auto Shared = [&](int v) { return Sides.size() > 1 && std::fabs(Ref[v].X) <= 0.05; };
			std::vector<int> Order; for (int v : Mine) if ((S.bMiddle || Ref[v].X * S.Sign > 0 || Shared(v)) && H[v] > Edge) Order.push_back(v);
			// near a groove only a clearly deeper point is a dent of its own
			const auto Rank = [&](int v) { return std::fabs(V[v]) * (Shared(v) ? 1.25 : 1.0); };
			std::sort(Order.begin(), Order.end(), [&](int a, int b) { return Rank(a) > Rank(b); }); std::vector<int> Kept;
			for (int v : Order)
			{
				if (Rank(v) < 1.0 || G.Departures.size() >= 8) break;
				bool bNew = true; for (int k : Kept) if (Length(P[v] - P[k]) < 3.0) bNew = false; if (!bNew) continue; Kept.push_back(v); if (Shared(v)) continue;
				double Ar = 0; Grid.Near(P[v], 4.0, [&](int j, double) { if (V[j] * V[v] > 0 && std::fabs(V[j]) > 0.5 * std::fabs(V[v])) Ar += A[j]; });
				FDeparture D; D.Mm = V[v]; D.WideCm = 2 * std::sqrt(Ar / 3.14159265); const FVec3 d = P[v] - C; D.OutCm = Dot(d, Out); D.UpCm = Dot(d, Up); D.Where = Detail::Where(D.OutCm, D.UpCm, S.Sign > 0, S.bMiddle);
				D.bLowerEdge = P[v].Z < C.Z && (H[v] < 0.5 * G.DepthCm || N[v].Z < -0.5); G.Departures.push_back(D);
			}
		}

		static std::string Offset(double O, double U)
		{
			std::string A = std::fabs(O) < 0.1 ? "" : Detail::Fmt("%.1f cm %s", std::fabs(O), O > 0 ? "outward" : "inward"), B = std::fabs(U) < 0.1 ? "" : Detail::Fmt("%.1f cm %s", std::fabs(U), U > 0 ? "above" : "below");
			return A.empty() && B.empty() ? "right at it" : A.empty() ? B : B.empty() ? A : A + " and " + B;
		}

		void Describe(FTierResult& Tr, const FRegion& G, std::vector<FNote>& Notes) const
		{
			const FLimits& L = I.Limits; auto& S = Tr.Sentences; const char* Ce = G.bHasMarker ? "marker" : "top";
			const auto Note = [&](const char* Code, const std::string& Text) { Notes.push_back({Code, Tr.Name, G.Side, Text}); };
			if (G.DepthCm < 0.05)
			{
				if (G.MoveCm < 0.05) { S.push_back(G.Side + ": no visible change from the reference."); return; }
				S.push_back(Detail::Fmt("%s: nothing stands out from the reference. Points move by up to %.1f cm, sinking by up to %.1f cm (%.0f mL in all). Where the change stops, the skin tilts by up to %.0f deg.", G.Side.c_str(), G.MoveCm, G.SinkCm, G.VolumeMl, G.EdgeSlopeDeg));
				if (G.EdgeSlopeDeg > L.EdgeSlopeDeg) Note("SHAPE_EDGE_OUTLINE", Detail::Fmt("expect a visible outline where the change stops: the skin tilts %.0f deg, %s", G.EdgeSlopeDeg, G.EdgeWhere.c_str()));
				return;
			}
			S.push_back(Detail::Fmt("%s: %.0f mL, standing %.1f cm off the reference at most. From the %s it reaches %.1f cm inward, %.1f outward, %.1f up and %.1f down. It faces %.0f deg outward and %.0f deg %s.", G.Side.c_str(), G.VolumeMl, G.DepthCm, Ce, G.InnerCm, G.OuterCm, G.UpperCm, G.LowerCm, G.FacingOutDeg, std::fabs(G.FacingUpDeg), G.FacingUpDeg >= 0 ? "up" : "down"));
			S.push_back(Detail::Fmt("%.0f%% of the volume lies outward of the %s and %.0f%% above it.", 100 * G.OuterShare, Ce, 100 * G.UpperShare));
			if (G.bHasMarker) S.push_back("Compared with the marker, the highest point is " + Offset(G.TopOutCm, G.TopUpCm) + ", the middle of the front half is " + Offset(G.MassOutCm, G.MassUpCm) + ", and the point furthest from the reference is " + Offset(G.FarOutCm, G.FarUpCm) + Detail::Fmt(". The marker itself faces %.0f deg outward and %.0f deg %s.", G.MarkerOutDeg, std::fabs(G.MarkerUpDeg), G.MarkerUpDeg >= 0 ? "up" : "down"));
			else S.push_back("Compared with the top, the middle of the front half is " + Offset(G.MassOutCm, G.MassUpCm) + ".");
			if (G.FoldDeg > 5) S.push_back(Detail::Fmt("Below, the skin turns inward by up to %.0f deg within about 1.4 cm, %.1f cm under the %s.", G.FoldDeg, G.FoldDownCm, Ce)); else if (G.DepthCm > 1) S.push_back("Below, it runs out softly without a fold.");
			if (G.DepthCm > 1 && G.RaisedWideCm > 0) S.push_back(Detail::Fmt("Seen from the front, the part that stands out more than half its depth is %.1f cm high and %.1f cm wide.", G.RaisedHighCm, G.RaisedWideCm));
			if (G.HangCm > 0) S.push_back(Detail::Fmt("It hangs: its lowest point is %.1f cm below the fold it hides.", G.HangCm));
			if (G.bHasFoldEnds)
			{
				const auto Goes = [](double V) { return std::fabs(V) < 0.1 ? std::string("level with its middle") : Detail::Fmt("%.1f cm %s its middle", std::fabs(V), V > 0 ? "above" : "below"); };
				S.push_back("The fold ends " + Goes(G.FoldInnerCm) + " on the inner side and " + Goes(G.FoldOuterCm) + " on the outer side.");
				if (G.ChannelDeepCm > 0) S.push_back(Detail::Fmt("Behind the form the opening reaches up to %.1f cm above the lowest skin", G.ChannelDeepCm) + (G.ChannelGapMm > 0 ? Detail::Fmt(" and is typically %.0f mm wide halfway up.", G.ChannelGapMm) : "."));
			}
			if (G.bHasBridge) S.push_back(std::fabs(G.BridgeCm) < 0.05 ? "Between the two forms, level with their folds, the skin lies on the reference." : Detail::Fmt("Between the two forms, level with their folds, the skin lies %s %.1f cm %s the reference.", G.BridgeCm > 0 ? "at least" : "up to", std::fabs(G.BridgeCm), G.BridgeCm > 0 ? "off" : "behind"));
			if (G.SharpBendDeg > 5) S.push_back(Detail::Fmt("The sharpest outward bend the morph adds in view is %.0f deg within 1 cm, ", G.SharpBendDeg) + Offset(G.SharpBendOutCm, G.SharpBendUpCm) + (G.bHasMarker ? " of the marker." : " of the top."));
			if (G.CreaseDeg > 5) S.push_back(Detail::Fmt("The sharpest inward crease it adds in view, away from the fold under the form, is %.0f deg within 1 cm, ", G.CreaseDeg) + Offset(G.CreaseOutCm, G.CreaseUpCm) + (G.bHasMarker ? " of the marker." : " of the top."));
			if (G.FoldedFaces > 0) S.push_back(Detail::Fmt("%d mesh face%s turned over against the skin around, the largest ", G.FoldedFaces, G.FoldedFaces > 1 ? "s are" : " is") + Offset(G.FoldedOutCm, G.FoldedUpCm) + (G.bHasMarker ? " of the marker." : " of the top."));
			S.push_back(Detail::Fmt("Where the morph stops, the skin tilts by up to %.0f deg (%.1f mm step), %s.", G.EdgeSlopeDeg, G.EdgeStepMm, G.EdgeWhere.c_str()));
			for (const FSection& O : G.Sections) S.push_back(Detail::Fmt("%s outline %+.1f cm: ", O.bLevel ? "Level" : "Upright", O.AtCm) + (O.Words.empty() ? "no clear bend" : O.Words) + ".");
			for (const FDeparture& D : G.Departures) if (std::fabs(D.Mm) >= 1.5) S.push_back(Detail::Fmt("%s of %.1f mm, about %.1f cm wide, %s%s.", D.Mm > 0 ? "Bump" : "Dent", std::fabs(D.Mm), D.WideCm, D.Where.c_str(), D.bLowerEdge ? " (near the lower fold, where a sharp turn is normal)" : ""));

			if (G.EdgeSlopeDeg > L.EdgeSlopeDeg && G.EdgeSlopeDeg > L.EdgeSlopePerCm * G.DepthCm) Note("SHAPE_EDGE_OUTLINE", Detail::Fmt("expect a visible outline where the morph stops: the skin tilts %.0f deg, %s", G.EdgeSlopeDeg, G.EdgeWhere.c_str()));
			if (G.LedgeShare > L.LedgeShare) Note("SHAPE_INNER_LEDGE", Detail::Fmt("expect it to look set on top of a thin layer: a raised shelf shows in %.0f%% of directions, clearest %s", 100 * G.LedgeShare, G.LedgeWhere.c_str()));
			const double HalfWide = std::max(1.0, 0.5 * (G.InnerCm + G.OuterCm));
			if (G.bHasMarker && std::hypot(G.TopOutCm, G.TopUpCm) > L.MarkerOff * HalfWide) Note("SHAPE_MARKER_OFF_TOP", "expect the marker to look out of place: the highest point is " + Offset(G.TopOutCm, G.TopUpCm) + " of it");
			if (G.bHasMarker && std::hypot(G.MassOutCm, G.MassUpCm) > L.MassOff * HalfWide) Note("SHAPE_MASS_OFF_MARKER", "expect the marker to look off-centre on the form: the middle of the front half is " + Offset(G.MassOutCm, G.MassUpCm));
			const FSection *Sc = nullptr, *Rd = nullptr, *Ho = nullptr; int Many = 0, Ridges = 0;
			for (const FSection& O : G.Sections)
			{
				if (O.bLevel && O.SecondCorner > L.SecondCornerDegPerCm) { ++Many; if (!Sc || O.SecondCorner > Sc->SecondCorner) Sc = &O; }
				if (O.bLevel && O.MaxBend > L.RidgeDegPerCm && O.MaxBend > L.RidgeRatio * O.MeanBend && O.MaxBendWideCm < L.RidgeWideCm && std::fabs(O.MaxBendAtCm) < 2) { ++Ridges; if (!Rd || O.MaxBend > Rd->MaxBend) Rd = &O; }
				if (O.HollowMm > L.HollowMm && (!Ho || O.HollowMm > Ho->HollowMm)) Ho = &O;
			}
			if (Sc) Note("SHAPE_SECOND_CORNER", Detail::Fmt("expect a second corner instead of one rounded form: %d level outline(s), clearest %+.1f cm from the centre on the outline at height %+.1f, after a stretch %.1f cm long that is nearly straight", Many, Sc->SecondCornerAtCm, Sc->AtCm, Sc->FlatCm));
			if (Rd && Ridges > 1) Note("SHAPE_RIDGE", Detail::Fmt("expect a ridge or pointed look: the level outline at height %+.1f bends %.0f deg/cm within %.1f cm near the centre, against an average of %.0f", Rd->AtCm, Rd->MaxBend, Rd->MaxBendWideCm, Rd->MeanBend));
			if (Ho) Note("SHAPE_HOLLOW", Detail::Fmt("expect a hollow %.1f mm deep, %+.1f cm along the %s outline at %+.1f", Ho->HollowMm, Ho->HollowAtCm, Ho->bLevel ? "level" : "upright", Ho->AtCm));
			// a short edge is nearly straight on any form
			if (G.SeenEdgeCm > 0.6 * (G.InnerCm + G.OuterCm) && G.SeenStraight > L.EdgeStraight && G.SeenTurnDeg > L.EdgeTurnDeg)
				Note("SHAPE_STRAIGHT_EDGE", Detail::Fmt("expect two fairly straight lines instead of one curve in the edge seen from the front: they make up %.0f%% of it and meet at a %.0f deg corner; seen from straight ahead, the corner is %s from the centre", 100 * G.SeenStraight, G.SeenTurnDeg, Offset(G.SeenCornerOutCm, G.SeenCornerUpCm).c_str()));
			if (G.DepthCm > 1 && G.RaisedHighCm > L.TallFront * G.RaisedWideCm && G.RaisedHighCm > L.TallAcross * G.RaisedAcrossCm)
				Note("SHAPE_TALL", Detail::Fmt("expect the form to look tall and narrow from the front: the part that stands out more than half its depth is %.1f cm high and %.1f cm wide, %.2f times as high as wide", G.RaisedHighCm, G.RaisedWideCm, G.RaisedHighCm / std::max(1e-6, G.RaisedWideCm)));
			if (G.SharpBendDeg > L.SharpBendDeg) Note("SHAPE_SHARP_BEND", Detail::Fmt("expect a sharp edge in the skin: it turns outward %.0f deg within 1 cm, ", G.SharpBendDeg) + Offset(G.SharpBendOutCm, G.SharpBendUpCm) + (G.bHasMarker ? " of the marker" : " of the top"));
			if (G.CreaseDeg > L.CreaseDeg) Note("SHAPE_SHARP_CREASE", Detail::Fmt("expect a hard crease away from the fold under the form: the skin turns inward %.0f deg within 1 cm, ", G.CreaseDeg) + Offset(G.CreaseOutCm, G.CreaseUpCm) + (G.bHasMarker ? " of the marker" : " of the top"));
			if (G.FoldedFaces > 0) Note("SHAPE_FOLDED_SKIN", Detail::Fmt("expect a pinch or a dark speck: %d mesh face%s turned over against the skin around, the largest ", G.FoldedFaces, G.FoldedFaces > 1 ? "s are" : " is") + Offset(G.FoldedOutCm, G.FoldedUpCm) + (G.bHasMarker ? " of the marker" : " of the top"));
			if (G.bHasBridge && G.BridgeCm > L.BridgeCm) Note("SHAPE_BRIDGE", Detail::Fmt("expect the two forms to look joined by a strip of skin: between them, level with their folds, it stands %.1f cm off the reference", G.BridgeCm));
			if (G.bHasFoldEnds && G.FoldInnerCm < L.FoldEndCm && G.FoldInnerDropCm > L.FoldEndCm) Note("SHAPE_FOLD_WRAP", Detail::Fmt("expect the front of the form to wrap around the inner end of its fold and join the surface there: instead of rising and running out, the fold drops %.1f cm toward that end", G.FoldInnerDropCm));
			if (G.TerraceShare > L.TerraceShare) Note("SHAPE_SECOND_LEVEL", Detail::Fmt("expect a line along the underside, like a second level: in %.0f%% of the cuts downward the skin flattens and bends again before the fold, typically %.1f cm from it and %.1f cm below the centre", 100 * G.TerraceShare, G.TerraceFoldCm, -G.TerraceUpCm));
			for (const FDeparture& D : G.Departures) if (!D.bLowerEdge && std::fabs(D.Mm) > L.DepartureMm) { Note("SHAPE_LOCAL_BUMP", Detail::Fmt("expect a %s of %.1f mm, %s", D.Mm > 0 ? "bump" : "dent", std::fabs(D.Mm), D.Where.c_str())); break; }
		}

		void Grow(FResult& R) const
		{
			for (size_t k = 1; k < R.Tiers.size(); ++k) for (size_t s = 0; s < R.Tiers[k].Regions.size(); ++s)
			{
				const FRegion &A = R.Tiers[k - 1].Regions[s], &B = R.Tiers[k].Regions[s]; const std::string Pair = R.Tiers[k - 1].Name + " to " + R.Tiers[k].Name;
				if (Dir * B.VolumeMl <= Dir * A.VolumeMl) R.Notes.push_back({"SHAPE_GROWTH_OUT_OF_ORDER", R.Tiers[k].Name, B.Side, Detail::Fmt("this size is not larger than the one before it (%.0f against %.0f mL)", B.VolumeMl, A.VolumeMl)});
				R.Growth.push_back(Detail::Fmt("%s, %s: volume %+.0f mL, depth %+.1f cm, reach %+.1f in, %+.1f out, %+.1f up, %+.1f down; centre moves %+.1f cm outward and %+.1f up; share outward of the centre %.0f%% to %.0f%%; middle of the front half %+.1f to %+.1f cm outward.", Pair.c_str(), B.Side.c_str(), B.VolumeMl - A.VolumeMl, B.DepthCm - A.DepthCm, B.InnerCm - A.InnerCm, B.OuterCm - A.OuterCm, B.UpperCm - A.UpperCm, B.LowerCm - A.LowerCm, B.CentreOutCm - A.CentreOutCm, B.CentreUpCm - A.CentreUpCm, 100 * A.OuterShare, 100 * B.OuterShare, A.MassOutCm, B.MassOutCm));
			}
		}
	};

	inline FResult DescribeShape(const FInput& In) { return FDescriber(In).Run(); }

	/** What changed since an earlier version measured the same way: tiers are matched by name, regions by side. */
	inline std::vector<std::string> CompareShapes(const FResult& Now, const FResult& Before)
	{
		std::vector<std::string> Out;
		for (const FTierResult& A : Now.Tiers) for (const FTierResult& B : Before.Tiers) if (A.Name == B.Name) for (const FRegion& a : A.Regions) for (const FRegion& b : B.Regions) if (a.Side == b.Side)
		{
			std::string S; const auto Add = [&](const char* What, double X, double Y, double Least, const char* Unit) { if (std::fabs(X - Y) >= Least) S += Detail::Fmt("%s%s %.1f to %.1f%s", S.empty() ? "" : ", ", What, Y, X, Unit); };
			Add("volume", a.VolumeMl, b.VolumeMl, std::max(3.0, 0.02 * b.VolumeMl), " mL"); Add("depth", a.DepthCm, b.DepthCm, 0.2, " cm"); Add("inward reach", a.InnerCm, b.InnerCm, 0.4, " cm"); Add("outward reach", a.OuterCm, b.OuterCm, 0.4, " cm");
			Add("upward reach", a.UpperCm, b.UpperCm, 0.4, " cm"); Add("downward reach", a.LowerCm, b.LowerCm, 0.4, " cm"); Add("hang", a.HangCm, b.HangCm, 0.2, " cm"); Add("sharpest outward bend", a.SharpBendDeg, b.SharpBendDeg, 8, " deg"); Add("sharpest inward crease", a.CreaseDeg, b.CreaseDeg, 8, " deg"); if (a.bHasBridge && b.bHasBridge) Add("skin between the forms off the reference", a.BridgeCm, b.BridgeCm, 0.1, " cm"); if (a.bHasFoldEnds && b.bHasFoldEnds) { Add("inner end of the fold", a.FoldInnerCm, b.FoldInnerCm, 0.4, " cm"); Add("outer end of the fold", a.FoldOuterCm, b.FoldOuterCm, 0.4, " cm"); Add("depth of the opening behind", a.ChannelDeepCm, b.ChannelDeepCm, 0.3, " cm"); } Add("height of the raised part", a.RaisedHighCm, b.RaisedHighCm, 0.4, " cm"); Add("width of the raised part", a.RaisedWideCm, b.RaisedWideCm, 0.4, " cm"); Add("height of the centre", a.CentreUpCm, b.CentreUpCm, 0.3, " cm"); Add("distance from the midline", a.CentreOutCm, b.CentreOutCm, 0.3, " cm");
			Add("share outward of the centre", 100 * a.OuterShare, 100 * b.OuterShare, 3, "%"); Add("share above the centre", 100 * a.UpperShare, 100 * b.UpperShare, 3, "%"); Add("middle of the front half outward", a.MassOutCm, b.MassOutCm, 0.2, " cm"); Add("tilt where the morph stops", a.EdgeSlopeDeg, b.EdgeSlopeDeg, 4, " deg");
			const auto Has = [&](const FResult& R, const std::string& Code) { for (const FNote& N : R.Notes) if (N.Code == Code && N.Tier == A.Name && N.Side == a.Side) return true; return false; };
			std::string New, Gone; for (const FNote& N : Now.Notes) if (N.Tier == A.Name && N.Side == a.Side && !Has(Before, N.Code)) New += " " + N.Code; for (const FNote& N : Before.Notes) if (N.Tier == A.Name && N.Side == a.Side && !Has(Now, N.Code)) Gone += " " + N.Code;
			Out.push_back(A.Name + ", " + a.Side + ": " + (S.empty() ? "no measurable change" : S) + "." + (New.empty() ? "" : " New notes:" + New + ".") + (Gone.empty() ? "" : " Notes that went away:" + Gone + "."));
		}
		return Out;
	}
}
}
