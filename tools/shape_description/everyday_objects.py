#!/usr/bin/env python3
# Copyright 2026 Solarian Industries LLC. All Rights Reserved.
"""Blind test of the shape description on everyday objects.

  everyday_objects.py make <folder> [count]   writes object_N.txt (for describe_shape), hides the planted faults in key.json
  everyday_objects.py draw <folder>           draws object_N.png (front, three-quarter, side, from above)

Describe every object from the data first, then open the pictures, then open key.json. Needs numpy and Pillow.
"""
import json, os, random, sys
import numpy as np

OBJECTS = {  # wall curve radius (0 = flat), mirrored pair, half width, half height, depth, painted emblem (a plus sign that should sit on the top)
    "pear on a board": (0, False, 8, 12, 5.5, False), "bread loaf on a tray": (0, False, 13, 7, 5, False), "nose on a mask": (13, False, 5, 9, 4.5, False),
    "scoop on a car bonnet": (60, False, 9, 13, 3.5, True), "pair of headlamps": (45, True, 9, 6, 4, False), "hill on a relief map": (0, False, 14, 9, 3, False),
    "hub cap with an emblem": (0, False, 11, 11, 3, True), "computer mouse with an emblem": (0, False, 7, 12, 4, True), "guitar body": (0, False, 8, 14, 3, False)}
OWN = {"nose on a mask": "ridge", "guitar body": "waist", "pear on a board": "narrow neck above"}      # features the clean object has anyway
FAULTS = ["none", "none", "top off centre", "second bulge", "ridge", "visible edge", "raised shelf", "dent"]
WAYS = {"right": (1, 0), "left": (-1, 0), "above": (0, 1), "below": (0, -1)}

def dome(u, z, a, b, d, p=.8):
    r = np.clip((u/a)**2+(z/b)**2, 0, 1); return d*(1-r)**(2+p)*(1+(1+p/2)*r)

def form(name, u, z, a, b, d):
    big = lambda *v: (sum(np.maximum(x, 0)**3 for x in v))**(1/3)      # rounded union
    if name.startswith("pear"): return big(dome(u, z+.3*b, a, .7*b, d), dome(u, z-.42*b, .58*a, .58*b, .62*d))
    if name.startswith("guitar"): return big(dome(u, z+.42*b, a, .58*b, d), dome(u, z-.48*b, .78*a, .52*b, .85*d))
    if name.startswith("nose"): t = np.clip((b-z)/(2*b), 0, 1); return d*np.clip(1-(u/(a*(.45+.55*t)))**2, 0, 1)**2*np.clip(t*1.5, 0, 1)**1.5*np.clip((z+b)/3.5, 0, 1)**1.2*(z < b)
    return dome(u, z, a, b, d)

def make(folder, count):
    rng = random.Random(int.from_bytes(os.urandom(8), "big")); os.makedirs(folder, exist_ok=True); key = {}
    for n in range(1, count+1):
        name = rng.choice(list(OBJECTS)); R, pair, a, b, d, stud = OBJECTS[name]; fault = rng.choice([f for f in FAULTS if stud or f != 'top off centre']); way = rng.choice(list(WAYS)); w = np.array(WAYS[way]); k = rng.uniform(.6, 1.4)
        half = 26 if pair else 20; g = np.arange(-half, half+.01, .5); h = np.arange(-18, 18.01, .5); U, Z = np.meshgrid(g, h); mid = 11 if pair else 0; Q = np.abs(U)-mid if pair else U
        H = form(name, Q, Z, a, b, d); r = np.sqrt((Q/a)**2+(Z/b)**2)
        if fault == "top off centre": H = form(name, Q-w[0]*2.2*k, Z-w[1]*2.2*k, a, b, d)
        if fault == "second bulge": H = np.maximum(H, 0)+dome(Q-w[0]*.68*a, Z-w[1]*.68*b, .42*a, .42*b, .5*k*d)
        if fault == "ridge": q = np.clip(np.abs(Q)/a, 0, 1); H = d*np.clip(1-(Z/b)**2, 0, 1)**2*(1-np.sqrt(q**2+.002/k))*(q < 1); H = np.maximum(H, 0)
        if fault == "visible edge": H = np.where(H > .05*d, H+.3*k, 0)
        if fault == "raised shelf": t = np.clip((1.05-r)/.15, 0, 1); H = .55*k*t*t*(3-2*t)+form(name, Q/.62, Z/.62, a, b, .7*d)
        if fault == "dent": H = H-.7*k*np.exp(-((Q-w[0]*.45*a)**2+(Z-w[1]*.45*b)**2)/2.2)*(H > .3)
        W = np.stack([U, 0*U, Z], -1) if not R else np.stack([R*np.sin(U/R), R*np.cos(U/R)-R, Z], -1); N = np.stack([0*U, 0*U+1, 0*U], -1) if not R else np.stack([np.sin(U/R), np.cos(U/R), 0*U], -1)
        near = np.hypot(Q, Z); S = 0*U; ref = (W+N*S[..., None]).reshape(-1, 3); full = (W+N*(S+H)[..., None]).reshape(-1, 3)
        c, m = len(g), len(h); i = np.arange((m-1)*c).reshape(m-1, c)[:, :-1].ravel(); T = np.r_[np.c_[i, i+1, i+c], np.c_[i+1, i+c+1, i+c]]; M = [int(np.argmin(np.hypot(U-s*mid, Z).ravel())) for s in ((1, -1) if pair else (1,))] if stud else []
        with open(f"{folder}/object_{n}.txt", "w") as f:
            f.write(f"vertices {len(ref)}\n"); np.savetxt(f, ref, "%.5f"); f.write(f"triangles {len(T)}\n"); np.savetxt(f, T, "%d"); f.write(f"markers {len(M)} {' '.join(map(str, M))}\ntier shape\n"); np.savetxt(f, full, "%.5f")
        np.savez(f"{folder}/object_{n}.npz", P=full, T=T, stud=((np.minimum(abs(Q), abs(Z)) < .3) & (near < 1.8)).ravel() & bool(stud)); key[n] = dict(object=name, fault=fault, way=way if fault in ("top off centre", "second bulge", "dent") else "", strength=round(k, 2), own=OWN.get(name, ''), note="way is seen on the character's left form when there is a pair; right = +X = the viewer's right in the pictures" )
    json.dump(key, open(f"{folder}/key.json", "w"), indent=1); print("made", count)

def view(P, N, T, dark, yaw, pitch, scale, size=(420, 360)):
    y, p = np.radians(yaw), np.radians(pitch); f = np.array([np.sin(y)*np.cos(p), np.cos(y)*np.cos(p), np.sin(p)]); r = np.array([np.cos(y), -np.sin(y), 0]); u = -np.cross(r, f); u = u*np.sign(u[2] if abs(u[2]) > 1e-6 else -u[1])
    X = P@r*scale+size[0]/2; Y = size[1]/2-P@u*scale; D = P@f; L = np.array([.5*r+.65*u+.55*f]).ravel(); L /= np.linalg.norm(L); C = (15+225*(.5+.5*N@L)**1.5)*np.where(dark, .55, 1); img = np.full(size[::-1], 255.); z = np.full(size[::-1], -1e9)
    for t in T:
        x, yy = X[t], Y[t]; x0, x1 = max(int(x.min()), 0), min(int(x.max())+1, size[0]-1); y0, y1 = max(int(yy.min()), 0), min(int(yy.max())+1, size[1]-1)
        if x1 < x0 or y1 < y0: continue
        d = (yy[1]-yy[2])*(x[0]-x[2])+(x[2]-x[1])*(yy[0]-yy[2])
        if abs(d) < 1e-9: continue
        gx, gy = np.meshgrid(np.arange(x0, x1+1), np.arange(y0, y1+1)); a = ((yy[1]-yy[2])*(gx-x[2])+(x[2]-x[1])*(gy-yy[2]))/d; b = ((yy[2]-yy[0])*(gx-x[2])+(x[0]-x[2])*(gy-yy[2]))/d; c = 1-a-b; o = (a >= -1e-6)&(b >= -1e-6)&(c >= -1e-6); dep = a*D[t[0]]+b*D[t[1]]+c*D[t[2]]; o &= dep > z[gy, gx]
        img[gy[o], gx[o]] = (a*C[t[0]]+b*C[t[1]]+c*C[t[2]])[o]; z[gy[o], gx[o]] = dep[o]
    return img

def draw(folder):
    from concurrent.futures import ProcessPoolExecutor
    n = 1
    while os.path.exists(f"{folder}/object_{n}.npz"): n += 1
    with ProcessPoolExecutor() as ex: list(ex.map(draw_one, [folder]*(n-1), range(1, n)))

def draw_one(folder, n):
    from PIL import Image
    q = np.load(f"{folder}/object_{n}.npz"); P, T, s = q["P"], q["T"], q["stud"]; F = np.cross(P[T[:, 1]]-P[T[:, 0]], P[T[:, 2]]-P[T[:, 0]]); F *= np.sign(F[:, 1].sum()); N = np.zeros_like(P)
    for k in range(3): np.add.at(N, T[:, k], F)
    N /= np.linalg.norm(N, axis=1)[:, None]; c = 400/(np.ptp(P[:, 0])+2); Image.fromarray(np.hstack([view(P, N, T, s, *v, c) for v in ((0, 0), (40, 15), (80, 5), (0, 70))]).astype(np.uint8)).save(f"{folder}/object_{n}.png")

if __name__ == "__main__":
    a = sys.argv[1:]
    if len(a) >= 2 and a[0] == "make": make(a[1], int(a[2]) if len(a) > 2 else 12)
    elif len(a) == 2 and a[0] == "draw": draw(a[1])
    else: sys.exit(__doc__)
