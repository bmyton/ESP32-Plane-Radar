"""Build src/data/water_data.cpp from OpenStreetMap.

Usage (needs shapely): python build_water.py osm.json src/data/water_data.cpp
osm.json is the reply from https://overpass-api.de/api/interpreter to this query,
with B = 46.85,-123.10,47.70,-121.85 (change BB below to match):
  [out:json][timeout:240];(way["natural"="coastline"](B);way["natural"="water"](B);
  relation["natural"="water"](B););out geom;
"""
import json, sys, math
from shapely.geometry import LineString, Polygon, box, Point
from shapely.ops import linemerge, unary_union, polygonize
from shapely.strtree import STRtree

els = json.load(open(sys.argv[1], encoding="utf-8"))["elements"]
BB = (-123.10, 46.85, -121.85, 47.70)  # lon/lat
frame = box(*BB)
KX, KY = 111.0 * math.cos(math.radians(47.3)), 111.0
pts = lambda g: [(p["lon"], p["lat"]) for p in g]

coast = [pts(e["geometry"]) for e in els if e["type"] == "way" and e.get("tags", {}).get("natural") == "coastline"]
faces = list(polygonize(unary_union([LineString(c) for c in coast] + [frame.exterior])))
faces = [f for f in faces if frame.buffer(1e-6).contains(f.representative_point())]
tree = STRtree(faces)
vote = [0] * len(faces)
for c in coast:  # OSM convention: water is on the right of a coastline way
    for (x1, y1), (x2, y2) in zip(c, c[1:]):
        dx, dy = x2 - x1, y2 - y1
        n = math.hypot(dx, dy)
        if n == 0: continue
        for side, w in ((1, 1), (-1, -1)):
            p = Point((x1+x2)/2 + side*dy/n*2e-6, (y1+y2)/2 - side*dx/n*2e-6)
            for i in tree.query(p, predicate="intersects"):
                vote[i] += w
water = [f for f, v in zip(faces, vote) if v > 0]

SKIP = {"wastewater", "pond", "basin", "swimming_pool", "stream", "ditch", "river", "canal"}
for e in els:
    t = e.get("tags", {})
    if t.get("natural") != "water" or t.get("water") in SKIP: continue
    if e["type"] == "way":
        g = pts(e["geometry"])
        if len(g) >= 4 and g[0] == g[-1]: water.append(Polygon(g).buffer(0))
    else:
        def rings(role):
            ls = [LineString(pts(m["geometry"])) for m in e["members"] if m.get("role") == role and m.get("geometry")]
            return list(polygonize(unary_union(ls))) if ls else []
        outer = unary_union(rings("outer"))
        if not outer.is_empty: water.append(outer.difference(unary_union(rings("inner"))))

w = unary_union(water).intersection(frame).simplify(0.0005)  # ~40-55 m
km2 = lambda r: Polygon(r).area * KX * KY
out = []
for p in getattr(w, "geoms", [w]):
    if p.geom_type != "Polygon" or km2(p.exterior) < 0.3: continue
    out.append(list(p.exterior.coords)[:-1])
    out += [list(h.coords)[:-1] for h in p.interiors if km2(h) >= 0.08]
n = sum(map(len, out))
print(len(out), "rings", n, "points", "water fraction %.2f" % (w.area / frame.area))

with open(sys.argv[2], "w", newline="\n") as f:
    f.write("// Generated from OpenStreetMap water data, (c) OpenStreetMap contributors (ODbL).\n")
    f.write("// Area: lat %.2f..%.2f, lon %.2f..%.2f (south Puget Sound).\n" % (BB[1], BB[3], BB[0], BB[2]))
    f.write('#include "data/water.h"\n\nnamespace data::water {\n\nconst Point kPoints[] = {\n')
    for r in out:
        for i in range(0, len(r), 4):
            f.write("    " + " ".join("{%d, %d}," % (round(y*1e5), round(x*1e5)) for x, y in r[i:i+4]) + "\n")
    f.write("};\n\nconst uint16_t kRingSizes[] = {\n")
    for i in range(0, len(out), 12):
        f.write("    " + " ".join("%d," % len(r) for r in out[i:i+12]) + "\n")
    f.write("};\n\nconst size_t kRingCount = sizeof(kRingSizes) / sizeof(kRingSizes[0]);\n\n}  // namespace data::water\n")
