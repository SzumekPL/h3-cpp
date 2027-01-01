#undef NDEBUG // keep asserts in Release builds
#include <h3.hpp>

#include <algorithm>
#include <cassert>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>
#ifdef _MSC_VER
#include <crtdbg.h>
#endif

// The wrapper must give exactly what the C API gives: the same indexes and numbers, or the same E_* code.
// Deliberate differences (fixes):
//  1. An invalid index cannot be in a Cell, DirectedEdge or Vertex; C computes with it and may answer nonsense.
//  2. parse() takes hexadecimal digits only; C also takes spaces, "0x" and any text after the digits.
//  3. at() and polygonToCells() refuse latitude over 90 and longitude over 180 degrees; C takes any finite number.
//  4. A result over the limit is std::errc::value_too_large before anything is allocated; polygonToCells() may first
//     find `limit` cells, and also refuses a polygon with too many cells in the box around it.
//  5. isNeighbor() of cells of two resolutions is false; C gives E_RES_MISMATCH.
//  6. compact() of cells of mixed resolutions is res_mismatch, and of repeated cells always duplicate_input; C may give
//     a wrong set.
//  7. A polygon ring of fewer than 3 points, over longitude 180 that also touches or crosses 0 (so also around a pole)
//     or all on one meridian is errc::domain; C gives no cells or wrong ones.
//  8. polygonToCells() fills wide polygons, for which C's function of that name fails.
//  9. disk(), diskDistances() and ring() near a pentagon have the cells of C in another order: nearest first.
// 10. ring() of a size close to the whole grid has the right cells; C gives wrong ones when its walk around several
//     pentagons happens to end where it began.

namespace {

std::uint64_t seed = 88172645463325252ull;
std::uint64_t rnd()
{
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
}

template <class T>
bool is(const h3::Result<T>& r, H3Error raw)
{
    return !r && r.error().code == std::error_code(static_cast<int>(raw), h3::category()) && !r.error().message.empty();
}
template <class T>
bool tooBig(const h3::Result<T>& r)
{
    return !r && r.error().code == std::errc::value_too_large && r.error().message.find("the limit") != std::string::npos;
}

// The same indexes in the same order, without the zeros of C.
template <class T>
bool same(const std::vector<T>& a, const std::vector<H3Index>& c)
{
    std::size_t n = 0;
    for (const H3Index h : c)
        if (h && (n >= a.size() || a[n++].index() != h))
            return false;
    return n == a.size();
}

bool samePoints(const h3::Ring& ring, const CellBoundary& b)
{
    for (int i = 0; i < b.numVerts; ++i)
        if (ring.at(i) != h3::LatLng::radians(b.verts[i].lat, b.verts[i].lng))
            return false;
    return static_cast<int>(ring.size()) == b.numVerts;
}

std::vector<H3Index> sorted(std::vector<H3Index> v)
{
    v.erase(std::remove(v.begin(), v.end(), H3Index{0}), v.end());
    std::sort(v.begin(), v.end());
    return v;
}
std::vector<H3Index> sorted(const std::vector<h3::Cell>& cells)
{
    std::vector<H3Index> v;
    for (const h3::Cell& c : cells)
        v.push_back(c.index());
    return sorted(std::move(v));
}

// The disk and the ring of C, as sets: the order may differ (fix 9).
void checkDisk(const h3::Cell& cell, int k)
{
    std::int64_t n = 0;
    assert(!maxGridDiskSize(k, &n));
    std::vector<H3Index> disk(static_cast<std::size_t>(n));
    std::vector<int> distances(disk.size());
    assert(!gridDiskDistances(cell.index(), k, disk.data(), distances.data()));
    std::vector<std::pair<H3Index, int>> raw, wrapped;
    for (std::size_t i = 0; i < disk.size(); ++i)
        if (disk[i])
            raw.push_back({disk[i], distances[i]});
    const auto withDistances = *cell.diskDistances(k);
    for (std::size_t i = 0; i < withDistances.size(); ++i) {
        wrapped.push_back({withDistances[i].cell.index(), withDistances[i].distance});
        assert(i == 0 ? withDistances[i].cell == cell : withDistances[i - 1].distance <= withDistances[i].distance);
    }
    std::sort(raw.begin(), raw.end());
    std::sort(wrapped.begin(), wrapped.end());
    assert(raw == wrapped);
    const auto cells = *cell.disk(k);
    assert(cells.size() == withDistances.size());
    for (std::size_t i = 0; i < cells.size(); ++i)
        assert(cells[i] == withDistances[i].cell);

    assert(!maxGridRingSize(k, &n));
    std::vector<H3Index> ring(static_cast<std::size_t>(n));
    assert(!gridRing(cell.index(), k, ring.data()) && sorted(*cell.ring(k)) == sorted(ring));
}

void checkCell(H3Index h)
{
    const h3::Cell cell = h3::orThrow(h3::Cell::fromIndex(h));
    const int res = getResolution(h);
    assert(cell.index() == h && cell.resolution() == res && cell.baseCell() == getBaseCellNumber(h));
    assert(cell.isPentagon() == (isPentagon(h) != 0));
    char text[17];
    assert(!h3ToString(h, text, sizeof text) && cell.toString() == text && *h3::Cell::parse(text) == cell);

    LatLng c;
    assert(!cellToLatLng(h, &c) && cell.center() == h3::LatLng::radians(c.lat, c.lng));
    assert(h3::Cell::at(cell.center(), res)->index() == h);
    CellBoundary b;
    assert(!cellToBoundary(h, &b));
    assert(samePoints(cell.boundary(), b));
    double area = 0;
    assert(!cellAreaKm2(h, &area) && cell.areaKm2() == area && area > 0);
    assert(!cellAreaM2(h, &area) && cell.areaM2() == area);

    for (const int r : {INT_MIN, -1, 0, res - 1, res, res + 1, 15, 16, INT_MAX}) {
        H3Index out = 0;
        std::int64_t n = 0;
        H3Error e = cellToParent(h, r, &out);
        const auto parent = cell.parent(r);
        assert(e ? is(parent, e) : parent->index() == out);
        e = cellToCenterChild(h, r, &out);
        const auto child = cell.centerChild(r);
        assert(e ? is(child, e) : child->index() == out);
        e = cellToChildrenSize(h, r, &n);
        const auto count = cell.childrenCount(r);
        assert(e ? is(count, e) : *count == n);
        const auto children = cell.children(r, 50);
        if (e)
            assert(is(children, e));
        else if (n > 50)
            assert(tooBig(children));
        else {
            std::vector<H3Index> all(static_cast<std::size_t>(n));
            assert(!cellToChildren(h, r, all.data()) && same(*children, all));
        }
    }

    for (const int k : {0, 1, 2, 5})
        checkDisk(cell, k);

    H3Index raw[6] = {};
    assert(!originToDirectedEdges(h, raw));
    const auto edges = cell.edges();
    assert(same(edges, {raw, raw + 6}) && edges.size() == (cell.isPentagon() ? 5u : 6u));
    for (const h3::DirectedEdge& e : edges) {
        assert(*h3::DirectedEdge::fromIndex(e.index()) == e && *h3::DirectedEdge::parse(e.toString()) == e);
        H3Index out = 0;
        assert(e.origin() == cell && !getDirectedEdgeDestination(e.index(), &out) && e.destination().index() == out);
        assert(h3::Cell::isValid(out) && cell.isNeighbor(e.destination()) && *cell.edgeTo(e.destination()) == e);
        assert(e.reversed().origin() == e.destination() && e.reversed().destination() == cell);
        CellBoundary line;
        assert(!directedEdgeToBoundary(e.index(), &line) && samePoints(e.boundary(), line));
        double length = 0;
        assert(!edgeLengthKm(e.index(), &length) && e.lengthKm() == length && length > 0);
        assert(!edgeLengthM(e.index(), &length) && e.lengthM() == length);
    }
    std::fill(raw, raw + 6, H3Index{0});
    assert(!cellToVertexes(h, raw));
    const auto vertexes = cell.vertexes();
    assert(same(vertexes, {raw, raw + 6}) && vertexes.size() == edges.size());
    for (const h3::Vertex& v : vertexes) {
        assert(*h3::Vertex::fromIndex(v.index()) == v);
        assert(!vertexToLatLng(v.index(), &c) && v.position() == h3::LatLng::radians(c.lat, c.lng));
    }
    assert(!cell.isNeighbor(cell) && is(cell.edgeTo(cell), E_NOT_NEIGHBORS));
    if (res > 0) // fix 5
        assert(!cell.isNeighbor(*cell.parent(res - 1)) && !cell.parent(res - 1)->isNeighbor(cell));
}

void checkPair(H3Index a, H3Index b)
{
    const h3::Cell from = *h3::Cell::fromIndex(a), to = *h3::Cell::fromIndex(b);
    std::int64_t n = 0;
    H3Error e = gridDistance(a, b, &n);
    const auto distance = from.distance(to);
    assert(e ? is(distance, e) : *distance == n);
    int neighbors = 0;
    assert(!areNeighborCells(a, b, &neighbors) && from.isNeighbor(to) == (neighbors != 0));
    LatLng p, q;
    assert(!cellToLatLng(a, &p) && !cellToLatLng(b, &q));
    assert(h3::distanceKm(from.center(), to.center()) == greatCircleDistanceKm(&p, &q));
    assert(h3::distanceM(from.center(), to.center()) == greatCircleDistanceM(&p, &q));
    const auto path = from.path(to, 2000);
    if (e)
        assert(is(path, e));
    else if (n + 1 > 2000)
        assert(tooBig(path));
    else {
        std::vector<H3Index> raw(static_cast<std::size_t>(n) + 1);
        e = gridPathCells(a, b, raw.data());
        assert(e ? is(path, e) : same(*path, raw) && path->front() == from && path->back() == to);
    }
}

void checkBadIndexes()
{
    int cells = 0, validEdges = 0, vertexes = 0, invalid = 0;
    for (int i = 0; i < 300'000; ++i) {
        H3Index h = rnd();
        if (i % 2) { // a valid cell, edge or vertex with one bit changed, or none
            const LatLng p{double(h % 3000) / 1000 - 1.5, double(h % 6000) / 1000 - 3};
            H3Index edges[6];
            assert(!latLngToCell(&p, static_cast<int>(rnd() % 16), &h));
            if (i % 3 == 1 && !originToDirectedEdges(h, edges))
                h = edges[1 + rnd() % 5];
            else if (i % 3 == 2)
                assert(!cellToVertex(h, static_cast<int>(rnd() % 5), &h));
            if (const unsigned bit = rnd() % 80; bit < 64)
                h ^= H3Index{1} << bit;
        }
        assert(h3::Cell::isValid(h) == (isValidCell(h) != 0));
        const auto cell = h3::Cell::fromIndex(h);
        const auto edge = h3::DirectedEdge::fromIndex(h);
        const auto vertex = h3::Vertex::fromIndex(h);
        assert(isValidCell(h) ? cell->index() == h : is(cell, E_CELL_INVALID));
        assert(isValidDirectedEdge(h) ? edge->index() == h : is(edge, E_DIR_EDGE_INVALID));
        assert(isValidVertex(h) ? vertex->index() == h : is(vertex, E_VERTEX_INVALID));
        (cell ? cells : edge ? validEdges : vertex ? vertexes : invalid) += 1;
    }
    assert(cells > 1000 && validEdges > 1000 && vertexes > 1000 && invalid > 1000);
    for (const char* text : {"", " ", "xyz", "0x8928308280fffff", " 8928308280fffff", "8928308280fffff ", "8928308280fffffg",
                             "-1", "+8928308280fffff", "8928308280fffff8928308280fffff"})
        assert(is(h3::Cell::parse(text), E_FAILED));
    assert(is(h3::Cell::parse("0"), E_CELL_INVALID) && is(h3::Vertex::parse("8928308280fffff"), E_VERTEX_INVALID));
    assert(*h3::Cell::parse("8928308280FFFFF") == *h3::Cell::parse("8928308280fffff"));
}

void checkBadPoints()
{
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    for (const double bad : {nan, inf, -inf}) {
        assert(is(h3::Cell::at(h3::LatLng::degrees(bad, 0), 5), E_LATLNG_DOMAIN));
        assert(is(h3::Cell::at(h3::LatLng::degrees(0, bad), 5), E_LATLNG_DOMAIN));
    }
    assert(is(h3::Cell::at(h3::LatLng::degrees(90.001, 0), 5), E_LATLNG_DOMAIN));  // fix 3
    assert(is(h3::Cell::at(h3::LatLng::degrees(0, 180.001), 5), E_LATLNG_DOMAIN)); // fix 3
    for (const double lat : {-90.0, 90.0})
        for (const double lng : {-180.0, 180.0})
            assert(h3::Cell::at(h3::LatLng::degrees(lat, lng), 15));
    for (const int res : {INT_MIN, -1, 16, INT_MAX}) {
        assert(is(h3::Cell::at(h3::LatLng::degrees(nan, 0), res), E_RES_DOMAIN));
        assert(is(h3::cellCount(res), E_RES_DOMAIN) && is(h3::pentagons(res), E_RES_DOMAIN));
        assert(is(h3::averageAreaKm2(res), E_RES_DOMAIN) && is(h3::averageEdgeLengthM(res), E_RES_DOMAIN));
    }
}

h3::Ring box(double south, double west, double north, double east)
{
    return {h3::LatLng::degrees(south, west), h3::LatLng::degrees(south, east), h3::LatLng::degrees(north, east),
            h3::LatLng::degrees(north, west)};
}

double areaKm2(const std::vector<h3::Cell>& cells)
{
    double sum = 0;
    for (const h3::Cell& c : cells)
        sum += c.areaKm2();
    return sum;
}

bool near(double a, double b, double part) { return std::abs(a - b) <= part * b; }

// Random polygons with a hole: the same cells as from C's stable polygonToCells.
void checkPolygons()
{
    std::size_t cells = 0, overAntimeridian = 0;
    for (int i = 0; i < 1500; ++i) {
        const double lat = double(rnd() % 17000) / 100 - 85, lng = double(rnd() % 36000) / 100 - 180;
        const int res = static_cast<int>(rnd() % 12) + 1, corners = static_cast<int>(rnd() % 6) + 3;
        const double size = 60 / std::pow(2.6, res) * (1 + double(rnd() % 100) / 50);
        h3::Polygon polygon;
        for (int hole = 0; hole < 2; ++hole) {
            h3::Ring ring;
            for (int c = 0; c < corners; ++c) {
                const double angle = 6.283185307179586 * c / corners, far = size * (hole ? 0.2 : 0.5 + double(rnd() % 50) / 100);
                double y = lat + far * std::sin(angle), x = lng + far * std::cos(angle);
                y = y > 90 ? 90 : y < -90 ? -90 : y;
                x = x > 180 ? x - 360 : x < -180 ? x + 360 : x;
                ring.push_back(h3::LatLng::degrees(y, x));
            }
            (hole ? polygon.holes.emplace_back() : polygon.outer) = ring;
        }
        std::vector<LatLng> outer, inner;
        for (const h3::LatLng& p : polygon.outer) {
            outer.push_back({p.latRadians(), p.lngRadians()});
            overAntimeridian += std::abs(p.lngDegrees() - polygon.outer[0].lngDegrees()) > 180;
        }
        for (const h3::LatLng& p : polygon.holes[0])
            inner.push_back({p.latRadians(), p.lngRadians()});
        GeoLoop hole{corners, inner.data()};
        const GeoPolygon raw{{corners, outer.data()}, 1, &hole};
        std::int64_t n = 0;
        assert(!maxPolygonToCellsSize(&raw, res, 0, &n));
        std::vector<H3Index> out(static_cast<std::size_t>(n));
        assert(!polygonToCells(&raw, res, 0, out.data()));
        const auto wrapped = h3::polygonToCells(polygon, res);
        assert(wrapped && sorted(*wrapped) == sorted(out));
        cells += wrapped->size();
    }
    assert(cells > 10000 && overAntimeridian > 10);

    const double earth = 510.0656e6, radians = 3.14159265358979323846 / 180; // km2
    // fix 8: a belt of 358 degrees, for which C guesses too little room
    h3::Polygon belt;
    for (const double lng : {-179., -60., 60., 179.})
        belt.outer.push_back(h3::LatLng::degrees(60, lng));
    for (const double lng : {179., 60., -60., -179.})
        belt.outer.push_back(h3::LatLng::degrees(80, lng));
    assert(near(areaKm2(*h3::polygonToCells(belt, 4)),
                earth / 2 * (std::sin(80 * radians) - std::sin(60 * radians)) * 358 / 360, 0.01));
    // Points in between make a cap around a pole and the whole world work.
    h3::Polygon cap;
    for (const double lng : {-180., -60., 60., 180.})
        cap.outer.push_back(h3::LatLng::degrees(60, lng));
    for (const double lng : {180., 0., -180.})
        cap.outer.push_back(h3::LatLng::degrees(90, lng));
    assert(near(areaKm2(*h3::polygonToCells(cap, 4)), earth / 2 * (1 - std::sin(60 * radians)), 0.01));
    // The two boxes of one antimeridian: 240 degrees wide is taken as the 120 on the other side.
    assert(*h3::polygonToCells({box(-10, -120, 10, 120), {}}, 3) == *h3::polygonToCells({box(-10, 120, 10, -120), {}}, 3));

    // Points on both 0 and 180 are fine while the ring does not go over 180: half of a belt around the equator.
    h3::Polygon half;
    for (const double lng : {0., 90., 180.})
        half.outer.push_back(h3::LatLng::degrees(-60, lng));
    for (const double lng : {180., 90., 0.})
        half.outer.push_back(h3::LatLng::degrees(60, lng));
    assert(near(areaKm2(*h3::polygonToCells(half, 4)), earth / 2 * std::sin(60 * radians), 0.01));

    // fix 7
    h3::Polygon onBoth; // from 0 east to 190, with points on 0 itself
    for (const double lng : {0., 90., 170., -170.})
        onBoth.outer.push_back(h3::LatLng::degrees(0, lng));
    for (const double lng : {-170., 170., 90., 0.})
        onBoth.outer.push_back(h3::LatLng::degrees(20, lng));
    h3::Polygon aroundPole, overBoth; // the second one from -20 east to 220
    for (const double lng : {-20., 60., 140., -140.})
        overBoth.outer.push_back(h3::LatLng::degrees(0, lng));
    for (const double lng : {-140., 140., 60., -20.})
        overBoth.outer.push_back(h3::LatLng::degrees(10, lng));
    for (const double lng : {-180., -90., 0., 90.})
        aroundPole.outer.push_back(h3::LatLng::degrees(60 + lng / 100, lng));
    for (const h3::Polygon& bad : std::vector<h3::Polygon>{
             {}, {{h3::LatLng::degrees(0, 0), h3::LatLng::degrees(1, 1)}, {}}, {box(0, 0, 5, 5), {{}}}, aroundPole, overBoth, onBoth,
             {box(-90, -180, 90, 180), {}}, {box(0, 0, 5, 5), {box(1, -180, 2, 180)}}, {box(0, 7, 5, 7), {}}})
        assert(is(h3::polygonToCells(bad, 3), E_DOMAIN));
    assert(h3::polygonToCells(onBoth, 3).error().message.find("longitude 180") != std::string::npos);
    assert(h3::polygonToCells({box(5, 0, 5, 5), {}}, 5)->empty()); // no height: nothing inside, no error
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    for (const h3::LatLng p : {h3::LatLng::degrees(nan, 1), h3::LatLng::degrees(1, nan), h3::LatLng::degrees(inf, 1),
                               h3::LatLng::degrees(1, -inf), h3::LatLng::degrees(91, 1), h3::LatLng::degrees(1, 181)}) {
        h3::Polygon bad{box(0, 0, 5, 5), {box(1, 1, 2, 2)}};
        bad.holes[0][3] = p;
        assert(is(h3::polygonToCells(bad, 3), E_LATLNG_DOMAIN));
        bad = {box(0, 0, 5, 5), {}};
        bad.outer[0] = p;
        assert(is(h3::polygonToCells(bad, 3), E_LATLNG_DOMAIN));
    }
    for (const int res : {INT_MIN, -1, 16, INT_MAX})
        assert(is(h3::polygonToCells({box(0, 0, 5, 5), {}}, res), E_RES_DOMAIN));
    assert(tooBig(h3::polygonToCells({box(0, 0, 5, 5), {}}, 15)));
    // The limit is for the cells, not for the estimate of C, which is 17 million for the outline of this one cell.
    const h3::Cell byPole = *h3::Cell::parse("89f29380ec7ffff");
    const h3::Polygon outline = h3::cellsToPolygons(std::vector<h3::Cell>{byPole})->front();
    assert(*h3::polygonToCells(outline, 9) == std::vector<h3::Cell>{byPole} && h3::polygonToCells(outline, 9, 1)->size() == 1);
    assert(tooBig(h3::polygonToCells(outline, 9, 0)) && tooBig(h3::polygonToCells(outline, 9, -1)));
    const h3::Polygon small{box(0, 0, 5, 5), {}};
    const auto count = static_cast<std::int64_t>(h3::polygonToCells(small, 5)->size());
    assert(h3::polygonToCells(small, 5, count)->size() == h3::polygonToCells(small, 5)->size());
    assert(tooBig(h3::polygonToCells(small, 5, count - 1)));
    // Small boxes, one over longitude 180 and one 60 degrees wide but 11 m from the pole.
    assert(h3::orThrow(h3::polygonToCells({box(10, 179.99, 10.01, -179.99), {}}, 12)).size() > 1000);
    assert(h3::orThrow(h3::polygonToCells({box(89.9999, 100, 89.99995, 160), {}}, 15)).size() > 10);
    // A strip of some 26 thousand cells: C would look at the 2 * 10^13 cells of the box around it.
    assert(tooBig(h3::polygonToCells({{h3::LatLng::degrees(1, 1), h3::LatLng::degrees(41, 41), h3::LatLng::degrees(41, 41.0000001)}, {}}, 15)));
}

// Random sets of cells: the same sets and outlines as from C.
void checkSets()
{
    int smaller = 0, poles = 0;
    for (int i = 0; i < 300; ++i) {
        const int res = static_cast<int>(rnd() % 13) + 2;
        const auto pentagons = *h3::pentagons(res - 2);
        const h3::Cell parent = i % 3 ? *h3::Cell::at(h3::LatLng::degrees(double(rnd() % 180) - 90, double(rnd() % 360) - 180), res - 2)
                                      : pentagons[rnd() % 12];
        std::vector<h3::Cell> cells = *parent.children(res);
        // orThrow, not *: a range-for over *parent.ring(1) would read a vector that is already destroyed.
        for (const h3::Cell& c : h3::orThrow(parent.ring(1)))
            for (const h3::Cell& child : h3::orThrow(c.children(res)))
                cells.push_back(child);
        for (std::size_t c = cells.size(); c > 1; --c) // shuffled, and with gaps
            std::swap(cells[c - 1], cells[rnd() % c]);
        cells.erase(cells.end() - static_cast<std::ptrdiff_t>(rnd() % (i % 5 ? 10 : cells.size())), cells.end());
        std::vector<H3Index> raw;
        for (const h3::Cell& c : cells)
            raw.push_back(c.index());

        std::vector<H3Index> out(raw.size());
        assert(!compactCells(raw.data(), out.data(), static_cast<std::int64_t>(raw.size())));
        const auto compacted = *h3::compact(cells);
        assert(sorted(compacted) == sorted(out));
        smaller += compacted.size() < cells.size();
        assert(sorted(*h3::uncompact(compacted, res)) == sorted(raw));

        LinkedGeoPolygon list;
        assert(!cellsToLinkedMultiPolygon(raw.data(), static_cast<int>(raw.size()), &list));
        const auto polygons = *h3::cellsToPolygons(cells);
        std::size_t at = 0;
        for (const LinkedGeoPolygon* p = &list; p; p = p->next, ++at) {
            std::size_t ring = 0;
            for (const LinkedGeoLoop* l = p->first; l; l = l->next, ++ring) {
                const h3::Ring& w = ring == 0 ? polygons[at].outer : polygons[at].holes[ring - 1];
                std::size_t point = 0;
                for (const LinkedLatLng* v = l->first; v; v = v->next, ++point)
                    assert(w.at(point) == h3::LatLng::radians(v->vertex.lat, v->vertex.lng));
                assert(point == w.size());
            }
            assert(ring == polygons[at].holes.size() + 1);
        }
        assert(at == polygons.size());
        destroyLinkedMultiPolygon(&list);

        // Back: the outlines hold the same cells, but for a set around or close to a pole.
        std::vector<h3::Cell> filled;
        bool aroundPole = false;
        for (const h3::Polygon& p : polygons) {
            const auto inside = h3::polygonToCells(p, res);
            assert(inside || is(inside, E_DOMAIN));
            aroundPole = aroundPole || !inside;
            if (inside)
                filled.insert(filled.end(), inside->begin(), inside->end());
        }
        assert(aroundPole || sorted(filled) == sorted(raw));
        poles += aroundPole;
    }
    assert(smaller > 200 && poles > 0 && poles < 20);

    const h3::Cell cell = *h3::Cell::parse("85283473fffffff");
    const auto children = *cell.children(8);
    assert(*h3::compact(children) == std::vector<h3::Cell>{cell});
    assert(h3::compact(children)->capacity() < children.size()); // no room kept for the largest possible result
    assert(*h3::uncompact(std::vector<h3::Cell>{cell}, 8) == children);
    assert(is(h3::uncompact(children, 7), E_RES_MISMATCH) && is(h3::uncompact(children, 16), E_RES_MISMATCH));
    assert(tooBig(h3::uncompact(children, 15)) && tooBig(cell.children(15)) && tooBig(cell.children(5, 0)));
    assert(h3::compact({})->empty() && h3::uncompact({}, 3)->empty() && h3::cellsToPolygons({})->empty());

    // fix 6: six children and a repeated one. C takes them for all seven and gives the parent.
    auto seven = *cell.children(6);
    seven[6] = seven[5];
    std::vector<H3Index> raw;
    for (const h3::Cell& c : seven)
        raw.push_back(c.index());
    std::vector<H3Index> wrong(7);
    assert(!compactCells(raw.data(), wrong.data(), 7) && wrong[0] == cell.index());
    assert(is(h3::compact(seven), E_DUPLICATE_INPUT));
    assert(is(h3::compact(std::vector<h3::Cell>{cell, cell}), E_DUPLICATE_INPUT));
    assert(is(h3::compact(std::vector<h3::Cell>{cell, children[0]}), E_RES_MISMATCH));
    assert(is(h3::cellsToPolygons(std::vector<h3::Cell>{cell, cell}), E_DUPLICATE_INPUT));
    assert(is(h3::cellsToPolygons(std::vector<h3::Cell>{cell, children[0]}), E_RES_MISMATCH));

    // A ring of cells: one polygon with one hole, and back.
    const auto outline = *h3::cellsToPolygons(*cell.ring(1));
    assert(outline.size() == 1 && outline[0].outer.size() == 18 && outline[0].holes.size() == 1 && outline[0].holes[0].size() == 6);
    assert(sorted(*h3::polygonToCells(outline[0], 5)) == sorted(*cell.ring(1)));
}

void checkBigDisks()
{
    const h3::Cell pentagon = h3::pentagons(9)->front();
    checkDisk(pentagon, 40);
    checkDisk(pentagon.ring(20)->front(), 40);
    checkDisk(h3::baseCells()[0], 30); // the whole grid is nearer
    std::size_t told = 0;
    const h3::Cell beside = pentagon.ring(5)->front();
    const auto around = *beside.diskDistances(20);
    for (const h3::CellDistance& c : around) // not from C: the steps of the walk
        if (const auto d = beside.distance(c.cell))
            assert(*d == c.distance), ++told;
        else
            assert(is(d, E_FAILED));
    assert(told > around.size() / 2 && told < around.size());
    // fix 10: against the distances of the walk
    const auto res1 = *h3::uncompact(h3::baseCells(), 1);
    for (std::size_t i = 0; i < res1.size(); i += 40) {
        std::vector<std::vector<H3Index>> rings(26);
        for (const h3::CellDistance& c : h3::orThrow(res1[i].diskDistances(25)))
            rings[static_cast<std::size_t>(c.distance)].push_back(c.cell.index());
        for (int k = 0; k <= 25; ++k)
            assert(sorted(*res1[i].ring(k)) == sorted(rings[static_cast<std::size_t>(k)]));
    }
    const h3::Cell closes = *h3::Cell::parse("8108bffffffffff");
    std::vector<H3Index> wrong(6 * 12);
    assert(!gridRing(closes.index(), 12, wrong.data()) && sorted(wrong) != sorted(*closes.ring(12)));
    assert(h3::baseCells()[0].ring(30)->empty() && h3::baseCells()[0].disk(30)->size() == 122);
    assert(h3::baseCells()[0].diskDistances(30)->capacity() < 1000); // not 2791, the size of such a disk in a large grid
    assert(pentagon.disk(300)->size() == 5u * 300 * 301 / 2 + 1); // 5 s in C, which goes 300 calls deep

    assert(is(pentagon.disk(-1), E_DOMAIN) && is(pentagon.ring(-1), E_DOMAIN) && is(pentagon.diskDistances(INT_MIN), E_DOMAIN));
    assert(tooBig(pentagon.disk(INT_MAX)) && tooBig(pentagon.ring(INT_MAX)) && tooBig(pentagon.diskDistances(100000)));
    const std::int64_t most = std::numeric_limits<std::int64_t>::max(); // counts as INT_MAX (fix 4)
    assert(tooBig(pentagon.disk(26755, most)) && tooBig(pentagon.diskDistances(37837, most)));
    assert(tooBig(pentagon.ring(715827883, most)) && tooBig(h3::baseCells()[0].children(15, most)));
    assert(tooBig(h3::uncompact(h3::baseCells(), 15, most)) && tooBig(h3::polygonToCells({box(0, 0, 50, 50), {}}, 15, most)));
    assert(tooBig(pentagon.disk(1, 6)) && pentagon.disk(1, 7)->size() == 6);
}

void checkNumbers()
{
    for (int res = 0; res <= 15; ++res) {
        double x = 0;
        std::int64_t n = 0;
        assert(!getHexagonAreaAvgKm2(res, &x) && *h3::averageAreaKm2(res) == x);
        assert(!getHexagonAreaAvgM2(res, &x) && *h3::averageAreaM2(res) == x);
        assert(!getHexagonEdgeLengthAvgKm(res, &x) && *h3::averageEdgeLengthKm(res) == x);
        assert(!getHexagonEdgeLengthAvgM(res, &x) && *h3::averageEdgeLengthM(res) == x);
        assert(!getNumCells(res, &n) && *h3::cellCount(res) == n);
    }
    const auto pole = h3::LatLng::degrees(90, 0), equator = h3::LatLng::degrees(0, 123);
    assert(near(h3::distanceKm(pole, equator), 10007.6, 0.0001) && near(h3::distanceM(pole, equator), 10007.6e3, 0.0001));
    assert(near(h3::LatLng::radians(1, 2).latDegrees(), 57.29577951308232, 1e-15));
    assert(near(h3::LatLng::radians(1, 2).lngDegrees(), 114.59155902616465, 1e-15));
    assert(near(h3::LatLng::degrees(90, 45).latRadians(), 1.5707963267948966, 1e-15));

    const h3::Cell a = h3::baseCells()[0], b = h3::baseCells()[1];
    assert(a < b && b > a && a <= b && b >= a && a <= a && a >= a && a != b && a == a);
    assert(!(b < a) && !(a > b) && !(b <= a) && !(a >= b) && !(a != a) && !(a == b) && !(a < a) && !(a > a));
    const std::unordered_set<h3::Cell> cells{a, b, a};
    const std::unordered_set<h3::DirectedEdge> edges{a.edges()[0], a.edges()[1], a.edges()[0]};
    const std::unordered_set<h3::Vertex> vertexes{a.vertexes()[0], a.vertexes()[1], a.vertexes()[0]};
    assert(cells.size() == 2 && edges.size() == 2 && vertexes.size() == 2);
}

void checkErrors()
{
    for (int e = E_FAILED; e < H3_ERROR_END; ++e) {
        const std::error_code code(e, h3::category());
        assert(code == static_cast<h3::errc>(e) && code.message() == describeH3Error(static_cast<H3Error>(e)));
    }
    assert(std::string_view(h3::category().name()) == "h3");
    assert(h3::cellCount(16).error().message == describeH3Error(E_RES_DOMAIN));
    static_assert(int(h3::errc::failed) == 1 && int(h3::errc::deleted_digit) == H3_ERROR_END - 1);
    const auto thrown = [](auto f) {
        try {
            f();
        } catch (const std::system_error& e) {
            return e.code() == h3::errc::res_domain ? std::string(e.what()) : std::string("another code");
        }
        return std::string("nothing");
    };
    const std::string text = describeH3Error(E_RES_DOMAIN);
    assert(thrown([] { h3::orThrow(h3::cellCount(16)); }).find(text) != std::string::npos);
    assert(h3::orThrow(h3::cellCount(0)) == 122);
    static_assert(!std::is_convertible_v<std::uint64_t, h3::Cell> && !std::is_constructible_v<h3::Cell, std::uint64_t> &&
                  !std::is_constructible_v<h3::Cell, h3::DirectedEdge> && !std::is_default_constructible_v<h3::Cell> &&
                  !std::is_constructible_v<h3::LatLng, double, double> && std::is_trivially_copyable_v<h3::Cell>);
}

} // namespace

int main()
{
#ifdef _MSC_VER // a failed assert prints and exits; no dialog
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    // From the README of H3 (the Statue of Liberty), not from the library.
    assert(h3::Cell::at(h3::LatLng::degrees(40.689167, -74.044444), 10)->toString() == "8a2a1072b59ffff");
    const h3::LatLng center = h3::Cell::parse("8a2a1072b59ffff")->center();
    assert(near(center.latDegrees(), 40.6894218437, 1e-10) && near(-center.lngDegrees(), 74.0444313999, 1e-10));
    assert(h3::cellCount(0) == 122 && h3::cellCount(15) == 569707381193162 && h3::baseCells().size() == 122);

    checkErrors();
    checkNumbers();
    checkBadIndexes();
    checkBadPoints();
    checkPolygons();
    checkSets();
    checkBigDisks();
    int cells = 0;
    for (int res = 0; res <= 15; ++res) {
        const auto pentagons = *h3::pentagons(res);
        assert(pentagons.size() == 12);
        for (const h3::Cell& p : pentagons) {
            assert(p.isPentagon());
            checkCell(p.index());
            for (const h3::DirectedEdge& e : p.edges())
                checkCell(e.destination().index()), checkPair(e.destination().index(), pentagons[0].index());
            ++cells;
        }
        H3Index last = pentagons[0].index();
        for (const h3::Cell& base : h3::baseCells()) {
            const H3Index h = base.centerChild(res)->index();
            checkCell(h);
            const auto any = *h3::Cell::at(h3::LatLng::degrees(double(rnd() % 18000) / 100 - 90, double(rnd() % 36000) / 100 - 180), res);
            checkCell(any.index());
            checkPair(h, any.index());
            checkPair(last, h);
            const auto near = *any.disk(3);
            checkPair(any.index(), near[rnd() % near.size()].index());
            last = h;
            cells += 2;
        }
    }
    std::printf("%d cells compared\n", cells);
}
