#pragma once
// C++17/C++23 wrapper for H3 4.6.0, the hexagonal grid of the Earth: a point to a cell, neighbours, parents and
// children, polygons to cells and back. A cell, a directed edge and a vertex are three separate types that always
// hold a valid index; coordinates name their unit. Errors carry the E_* code (h3::errc) as std::error_code.

#include <h3api.h>

#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace h3 {

// Everything up to defaultLimit is shared by the C++17 and C++23 variants below: one category object, so error codes
// compare equal in a program that mixes both standards.

// The values of H3ErrorCodes: e.code == h3::errc::pentagon.
enum class errc {
    failed = E_FAILED,
    domain = E_DOMAIN,
    latlng_domain = E_LATLNG_DOMAIN,
    res_domain = E_RES_DOMAIN,
    cell_invalid = E_CELL_INVALID,
    dir_edge_invalid = E_DIR_EDGE_INVALID,
    undir_edge_invalid = E_UNDIR_EDGE_INVALID,
    vertex_invalid = E_VERTEX_INVALID,
    pentagon = E_PENTAGON,
    duplicate_input = E_DUPLICATE_INPUT,
    not_neighbors = E_NOT_NEIGHBORS,
    res_mismatch = E_RES_MISMATCH,
    memory_alloc = E_MEMORY_ALLOC,
    memory_bounds = E_MEMORY_BOUNDS,
    option_invalid = E_OPTION_INVALID,
    index_invalid = E_INDEX_INVALID,
    base_cell_domain = E_BASE_CELL_DOMAIN,
    digit_domain = E_DIGIT_DOMAIN,
    deleted_digit = E_DELETED_DIGIT,
};

} // namespace h3

template <>
struct std::is_error_code_enum<h3::errc> : std::true_type {};

namespace h3 {

// name() "h3", message() from describeH3Error.
inline const std::error_category& category() noexcept
{
    struct Category : std::error_category {
        const char* name() const noexcept override { return "h3"; }
        std::string message(int c) const override { return ::describeH3Error(static_cast<H3Error>(c)); }
    };
    static const Category c;
    return c;
}

inline std::error_code make_error_code(errc e) noexcept { return {static_cast<int>(e), category()}; }

struct Error {
    std::error_code code; // compare: e.code == h3::errc::res_domain
    std::string message;  // code.message(), or a clearer text for the errors the wrapper itself finds
};

// How many cells a function may allocate when the caller gives no limit of their own (80 MB of indexes). One cell
// has up to 4.7 million million children. Over the limit: std::errc::value_too_large, before anything is allocated
// (polygonToCells may first find `limit` cells). A limit over INT_MAX counts as INT_MAX.
inline constexpr std::int64_t defaultLimit = 10'000'000;

} // namespace h3

// C++23: std::expected and std::span. Older: the header-only tl::expected and span-lite (which
// itself uses std::span in C++20), fetched by CMake and installed next to this header.
// Each variant opens its own inline namespace, so a program mixing C++17 and C++23 targets gets
// distinct symbols instead of one inline function name with two different return types.
#if __has_include(<version>)
#include <version>
#endif
#if defined(__cpp_lib_expected) && __cpp_lib_expected >= 202202L
#include <expected>
#include <span>
namespace h3 { inline namespace cxx23 {
using std::expected;
using std::span;
using std::unexpected;
#else
#include <nonstd/span.hpp>
#include <tl/expected.hpp>
namespace h3 { inline namespace cxx17 {
using nonstd::span;
using tl::expected;
using tl::unexpected;
#endif

// Not in a range-for: `for (auto& c : *cell.disk(1))` reads a vector that is already destroyed, with some compilers in
// C++23 too. Name the result first, or write orThrow(cell.disk(1)).
template <class T>
using Result = expected<T, Error>;

// The exception API for every function: throws std::system_error(code, message).
template <class T>
T orThrow(Result<T> r)
{
    if (!r) {
        const Error& e = r.error();
        if (e.message == e.code.message())
            throw std::system_error(e.code); // what() would repeat the same text twice
        throw std::system_error(e.code, e.message);
    }
    if constexpr (!std::is_void_v<T>)
        return std::move(*r);
}

namespace detail {

inline unexpected<Error> fail(std::error_code e) { return unexpected<Error>(Error{e, e.message()}); }
inline unexpected<Error> fail(std::error_code e, std::string why) { return unexpected<Error>(Error{e, std::move(why)}); }
inline unexpected<Error> fail(H3Error e) { return fail(std::error_code(static_cast<int>(e), category())); }

// For calls that cannot fail on a valid index. Should one fail after all, it is not silent.
inline void sure(H3Error e)
{
    if (e)
        throw std::system_error(static_cast<int>(e), category());
}

// n as the size of a vector. Never over INT_MAX (16 GB of indexes), whatever the limit: C counts the cells of a disk in
// an int, and in a 32-bit program a size_t would hold only a part of n, while C would write all of it.
inline Result<std::size_t> room(std::int64_t n, std::int64_t limit)
{
    limit = std::min<std::int64_t>(limit, INT_MAX);
    if (n > limit)
        return fail(std::make_error_code(std::errc::value_too_large),
                    "room for " + std::to_string(n) + " cells needed, the limit is " + std::to_string(limit));
    return static_cast<std::size_t>(n);
}

inline constexpr double pi = 3.14159265358979323846;

struct Access; // makes a Cell, DirectedEdge or Vertex from an index that C has just produced

// What the three index types have in common.
template <class Self, errc Invalid>
class Index {
public:
    // Errors: cell_invalid, dir_edge_invalid or vertex_invalid, by the type.
    static Result<Self> fromIndex(std::uint64_t index)
    {
        if (!Self::isValid(index))
            return fail(make_error_code(Invalid));
        return Self(index);
    }

    // Hexadecimal digits and nothing else, as toString() writes them: "8928308280fffff". C would also take leading
    // spaces, "0x" and any text after the digits. Errors: failed (not such a number), or as fromIndex.
    static Result<Self> parse(std::string_view text)
    {
        std::uint64_t index = 0;
        const char* const end = text.data() + text.size();
        const auto r = std::from_chars(text.data(), end, index, 16);
        if (r.ec != std::errc() || r.ptr != end)
            return fail(make_error_code(errc::failed), "not a hexadecimal 64-bit number");
        return fromIndex(index);
    }

    std::uint64_t index() const noexcept { return index_; }

    std::string toString() const
    {
        char text[17];
        sure(::h3ToString(index_, text, sizeof text));
        return text;
    }

    int resolution() const noexcept { return ::getResolution(index_); } // 0 (coarsest) .. 15

    friend bool operator==(const Self& a, const Self& b) noexcept { return a.index() == b.index(); }
    friend bool operator!=(const Self& a, const Self& b) noexcept { return a.index() != b.index(); }
    friend bool operator<(const Self& a, const Self& b) noexcept { return a.index() < b.index(); }
    friend bool operator>(const Self& a, const Self& b) noexcept { return a.index() > b.index(); }
    friend bool operator<=(const Self& a, const Self& b) noexcept { return a.index() <= b.index(); }
    friend bool operator>=(const Self& a, const Self& b) noexcept { return a.index() >= b.index(); }

protected:
    explicit Index(std::uint64_t index) noexcept : index_(index) {}

private:
    std::uint64_t index_;
};

} // namespace detail

// A point on the Earth. Made and read only by a function that names the unit, so degrees never pass for radians.
// It may hold any numbers; the functions that take one check it.
class LatLng {
public:
    static LatLng degrees(double lat, double lng) noexcept { return {::degsToRads(lat), ::degsToRads(lng)}; }
    static LatLng radians(double lat, double lng) noexcept { return {lat, lng}; }

    double latDegrees() const noexcept { return ::radsToDegs(lat_); }
    double lngDegrees() const noexcept { return ::radsToDegs(lng_); }
    double latRadians() const noexcept { return lat_; }
    double lngRadians() const noexcept { return lng_; }

    // Latitude in -90..90 and longitude in -180..180 degrees; false for NaN and infinity.
    bool isValid() const noexcept
    {
        constexpr double rounding = 1e-12;
        return std::fabs(lat_) <= detail::pi / 2 + rounding && std::fabs(lng_) <= detail::pi + rounding;
    }

    friend bool operator==(const LatLng& a, const LatLng& b) noexcept { return a.lat_ == b.lat_ && a.lng_ == b.lng_; }
    friend bool operator!=(const LatLng& a, const LatLng& b) noexcept { return !(a == b); }

private:
    LatLng(double lat, double lng) noexcept : lat_(lat), lng_(lng) {}
    double lat_, lng_; // radians, as in C: no rounding between the two
};

using Ring = std::vector<LatLng>; // a closed line; the first point is not repeated at the end

struct Polygon {
    Ring outer;
    std::vector<Ring> holes;
};

class DirectedEdge;
class Vertex;
struct CellDistance;
inline Result<std::int64_t> cellCount(int resolution);

// One cell of the grid: a hexagon, or one of the 12 pentagons of each resolution. Always valid, so there is no
// default constructor; use std::optional<Cell> for "no cell".
class Cell : public detail::Index<Cell, errc::cell_invalid> {
public:
    static bool isValid(std::uint64_t index) noexcept { return ::isValidCell(index) != 0; }

    // The cell that contains the point. Errors: res_domain (not 0..15), latlng_domain (see LatLng::isValid; C takes
    // any finite numbers).
    static Result<Cell> at(LatLng p, int resolution);

    LatLng center() const;
    Ring boundary() const; // counter-clockwise, 5 to 10 points

    int baseCell() const noexcept { return ::getBaseCellNumber(index()); } // 0..121
    bool isPentagon() const noexcept { return ::isPentagon(index()) != 0; }

    double areaKm2() const;
    double areaM2() const;

    // Errors: res_domain (not 0..15), res_mismatch (finer than this cell).
    Result<Cell> parent(int resolution) const;
    // Errors of the three: res_domain (not in resolution()..15).
    Result<Cell> centerChild(int resolution) const;
    Result<std::int64_t> childrenCount(int resolution) const;
    Result<std::vector<Cell>> children(int resolution, std::int64_t limit = defaultLimit) const;

    // All cells at most k steps away, this one first and the nearer before the farther. Errors: domain (k < 0),
    // value_too_large (3k(k+1)+1, the number of cells without a pentagon among them, is over the limit).
    Result<std::vector<Cell>> disk(int k, std::int64_t limit = defaultLimit) const;
    Result<std::vector<CellDistance>> diskDistances(int k, std::int64_t limit = defaultLimit) const;
    // The cells exactly k steps away. The limit is for the whole disk: near a pentagon all of it has to be walked.
    Result<std::vector<Cell>> ring(int k, std::int64_t limit = defaultLimit) const;

    // Steps between the cells. Errors: res_mismatch; failed when H3 cannot tell: the base cells of the two are not
    // neighbours, or a pentagon is in the way.
    Result<std::int64_t> distance(Cell to) const;
    // A line of cells with both ends. Errors: as distance, value_too_large (in fine resolutions it has millions).
    Result<std::vector<Cell>> path(Cell to, std::int64_t limit = defaultLimit) const;

    bool isNeighbor(Cell other) const; // false for the cell itself and for another resolution
    Result<DirectedEdge> edgeTo(Cell neighbor) const; // Errors: not_neighbors
    std::vector<DirectedEdge> edges() const;          // 6, of a pentagon 5
    std::vector<Vertex> vertexes() const;             // 6, of a pentagon 5

private:
    friend struct detail::Access;
    friend class detail::Index<Cell, errc::cell_invalid>;
    explicit Cell(std::uint64_t index) noexcept : Index(index) {}
};

struct CellDistance {
    Cell cell;
    int distance;
};

// The border between two neighbours, seen from one of them.
class DirectedEdge : public detail::Index<DirectedEdge, errc::dir_edge_invalid> {
public:
    static bool isValid(std::uint64_t index) noexcept { return ::isValidDirectedEdge(index) != 0; }

    Cell origin() const;
    Cell destination() const;
    DirectedEdge reversed() const;
    Ring boundary() const; // the line between the two cells: 2 points, or 3 across an icosahedron edge

    double lengthKm() const;
    double lengthM() const;

private:
    friend struct detail::Access;
    friend class detail::Index<DirectedEdge, errc::dir_edge_invalid>;
    explicit DirectedEdge(std::uint64_t index) noexcept : Index(index) {}
};

// A corner shared by three cells; the same index from each of them.
class Vertex : public detail::Index<Vertex, errc::vertex_invalid> {
public:
    static bool isValid(std::uint64_t index) noexcept { return ::isValidVertex(index) != 0; }

    LatLng position() const;

private:
    friend struct detail::Access;
    friend class detail::Index<Vertex, errc::vertex_invalid>;
    explicit Vertex(std::uint64_t index) noexcept : Index(index) {}
};

namespace detail {

struct Access {
    template <class T>
    static T make(H3Index h) { return T(h); }

    // C marks unused places with 0. There may be millions of them, so the result gets room only for the others.
    template <class T>
    static std::vector<T> nonZero(const H3Index* h, std::size_t n)
    {
        std::vector<T> out;
        out.reserve(n - static_cast<std::size_t>(std::count(h, h + n, H3Index{0})));
        for (std::size_t i = 0; i < n; ++i)
            if (h[i])
                out.push_back(T(h[i]));
        return out;
    }
    template <class T>
    static std::vector<T> nonZero(const std::vector<H3Index>& h) { return nonZero<T>(h.data(), h.size()); }
};

inline Ring points(const CellBoundary& b)
{
    Ring out;
    for (int i = 0; i < b.numVerts; ++i)
        out.push_back(LatLng::radians(b.verts[i].lat, b.verts[i].lng));
    return out;
}

inline std::vector<H3Index> indexes(span<const Cell> cells)
{
    std::vector<H3Index> out;
    out.reserve(cells.size());
    for (const Cell& c : cells)
        out.push_back(c.index());
    return out;
}

inline Result<std::size_t> diskSize(int k, std::int64_t limit)
{
    std::int64_t n = 0;
    if (const H3Error e = ::maxGridDiskSize(k, &n))
        return fail(e);
    return room(n, limit);
}

// Calls f(distance, cells) for each ring around the origin, 0 to k. C's fast functions give up near a pentagon; its
// own way out calls itself k deep and slows down with k cubed (7 s for k = 320), so this one goes ring by ring.
template <class F>
void walkRings(H3Index origin, int k, F f)
{
    std::vector<H3Index> before, ring{origin}, next; // each sorted
    f(0, ring);
    for (int distance = 1; distance <= k && !ring.empty(); ++distance) {
        next.clear();
        for (const H3Index h : ring) {
            H3Index touching[7] = {}; // h too, and 0 for a pentagon
            sure(::gridDisk(h, 1, touching));
            for (const H3Index c : touching)
                if (c && !std::binary_search(ring.begin(), ring.end(), c) &&
                    !std::binary_search(before.begin(), before.end(), c))
                    next.push_back(c);
        }
        std::sort(next.begin(), next.end());
        next.erase(std::unique(next.begin(), next.end()), next.end());
        before.swap(ring);
        ring.swap(next);
        f(distance, ring);
    }
}

// NULL for a ring that C can fill. The others would give no cells or wrong ones, without an error.
inline const char* whatIsWrong(const Ring& ring)
{
    if (ring.size() < 3 || ring.size() > INT_MAX)
        return "a ring of a polygon needs 3 points or more (up to INT_MAX)";
    bool over0 = false, over180 = false, wide = false;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const double from = ring[i].lngRadians(), to = ring[(i + 1) % ring.size()].lngRadians();
        const double step = std::fabs(to - from);
        if (step > pi) // C takes the other, shorter way, and then counts the longitudes of the whole ring from 0 to 360
            over180 = true;
        else if (from == 0 || (from < 0) != (to < 0)) // also a point on 0, which C then leaves out of the box
            over0 = true;
        wide = wide || (step > 1e-15 && 2 * pi - step > 1e-15);
    }
    if (over0 && over180)
        return "a ring of a polygon crosses longitude 180 and also crosses or touches 0: cut it at one of them";
    if (!wide)
        return "a ring of a polygon has all points on one meridian (-180 and 180 are the same one)";
    return nullptr;
}

// min and max with their type named: without it, the macros of <windows.h> take them.
// About how many cells C looks at to fill a ring: all in the box around it, also when the ring is a thin diagonal strip.
inline double cellsInBox(const Ring& ring, int resolution)
{
    bool over180 = false;
    for (std::size_t i = 0; i < ring.size(); ++i)
        over180 = over180 || std::fabs(ring[i].lngRadians() - ring[(i + 1) % ring.size()].lngRadians()) > pi;
    double south = pi, north = -pi, west = 2 * pi, east = -2 * pi;
    for (const LatLng& p : ring) {
        const double lng = over180 && p.lngRadians() < 0 ? p.lngRadians() + 2 * pi : p.lngRadians();
        south = std::min<double>(south, p.latRadians());
        north = std::max<double>(north, p.latRadians());
        west = std::min<double>(west, lng);
        east = std::max<double>(east, lng);
    }
    const double cell = 4 * pi / static_cast<double>(orThrow(cellCount(resolution))); // its area on a sphere of radius 1
    const double toEquator = south < 0 && north > 0 ? 0 : std::min<double>(std::fabs(south), std::fabs(north));
    const double sides = 2 * (north - south + (east - west) * std::cos(toEquator));
    return ((east - west) * (std::sin(north) - std::sin(south)) + sides * std::sqrt(cell)) / cell;
}

inline double number(H3Error (*f)(H3Index, double*), H3Index h)
{
    double out = 0;
    sure(f(h, &out));
    return out;
}

inline Result<double> average(H3Error (*f)(int, double*), int resolution)
{
    double out = 0;
    if (const H3Error e = f(resolution, &out))
        return fail(e);
    return out;
}

} // namespace detail

inline Result<Cell> Cell::at(LatLng p, int resolution)
{
    if (resolution < 0 || resolution > 15)
        return detail::fail(make_error_code(errc::res_domain));
    if (!p.isValid())
        return detail::fail(make_error_code(errc::latlng_domain));
    const ::LatLng c{p.latRadians(), p.lngRadians()};
    H3Index out = 0;
    if (const H3Error e = ::latLngToCell(&c, resolution, &out))
        return detail::fail(e);
    return Cell(out);
}

inline LatLng Cell::center() const
{
    ::LatLng c{};
    detail::sure(::cellToLatLng(index(), &c));
    return LatLng::radians(c.lat, c.lng);
}

inline Ring Cell::boundary() const
{
    CellBoundary b{};
    detail::sure(::cellToBoundary(index(), &b));
    return detail::points(b);
}

inline double Cell::areaKm2() const { return detail::number(::cellAreaKm2, index()); }
inline double Cell::areaM2() const { return detail::number(::cellAreaM2, index()); }

inline Result<Cell> Cell::parent(int resolution) const
{
    H3Index out = 0;
    if (const H3Error e = ::cellToParent(index(), resolution, &out))
        return detail::fail(e);
    return Cell(out);
}

inline Result<Cell> Cell::centerChild(int resolution) const
{
    H3Index out = 0;
    if (const H3Error e = ::cellToCenterChild(index(), resolution, &out))
        return detail::fail(e);
    return Cell(out);
}

inline Result<std::int64_t> Cell::childrenCount(int resolution) const
{
    std::int64_t n = 0;
    if (const H3Error e = ::cellToChildrenSize(index(), resolution, &n))
        return detail::fail(e);
    return n;
}

inline Result<std::vector<Cell>> Cell::children(int resolution, std::int64_t limit) const
{
    const auto count = childrenCount(resolution);
    if (!count)
        return unexpected<Error>(count.error());
    const auto n = detail::room(*count, limit);
    if (!n)
        return unexpected<Error>(n.error());
    std::vector<H3Index> out(*n);
    if (const H3Error e = ::cellToChildren(index(), resolution, out.data()))
        return detail::fail(e);
    return detail::Access::nonZero<Cell>(out);
}

inline Result<std::vector<CellDistance>> Cell::diskDistances(int k, std::int64_t limit) const
{
    const auto n = detail::diskSize(k, limit);
    if (!n)
        return unexpected<Error>(n.error());
    std::vector<CellDistance> out;
    std::vector<H3Index> cells(*n);
    std::vector<int> distances(*n);
    if (!::gridDiskDistancesUnsafe(index(), k, cells.data(), distances.data())) {
        out.reserve(*n);
        for (std::size_t i = 0; i < *n; ++i)
            out.push_back({Cell(cells[i]), distances[i]});
    } else {
        detail::walkRings(index(), k, [&](int distance, const std::vector<H3Index>& ring) {
            for (const H3Index h : ring)
                out.push_back({Cell(h), distance});
        });
    }
    return out;
}

inline Result<std::vector<Cell>> Cell::disk(int k, std::int64_t limit) const
{
    const auto n = detail::diskSize(k, limit);
    if (!n)
        return unexpected<Error>(n.error());
    std::vector<H3Index> out(*n);
    if (::gridDiskUnsafe(index(), k, out.data())) {
        out.clear();
        detail::walkRings(index(), k, [&](int, const std::vector<H3Index>& ring) {
            out.insert(out.end(), ring.begin(), ring.end());
        });
    }
    return detail::Access::nonZero<Cell>(out);
}

inline Result<std::vector<Cell>> Cell::ring(int k, std::int64_t limit) const
{
    const auto n = detail::diskSize(k, limit);
    if (!n)
        return unexpected<Error>(n.error());
    // C's fast way only looks whether the walk ends where it began, which it may also do with several pentagons inside,
    // and then the cells are wrong. In a disk of under 1/20 of the grid there is at most one, and that one it notices:
    // pentagons are at least sqrt(cells / 10) steps apart.
    const bool fast = *n < static_cast<std::uint64_t>(orThrow(cellCount(resolution()))) / 20;
    std::vector<H3Index> out(k == 0 ? 1 : 6 * static_cast<std::size_t>(k));
    if (!fast || ::gridRingUnsafe(index(), k, out.data())) {
        out.clear(); // stays empty when the whole grid is nearer than k
        detail::walkRings(index(), k, [&](int distance, const std::vector<H3Index>& ring) {
            if (distance == k)
                out = ring;
        });
    }
    return detail::Access::nonZero<Cell>(out);
}

inline Result<std::int64_t> Cell::distance(Cell to) const
{
    std::int64_t out = 0;
    if (const H3Error e = ::gridDistance(index(), to.index(), &out))
        return detail::fail(e);
    return out;
}

inline Result<std::vector<Cell>> Cell::path(Cell to, std::int64_t limit) const
{
    std::int64_t n = 0;
    if (const H3Error e = ::gridPathCellsSize(index(), to.index(), &n))
        return detail::fail(e);
    const auto size = detail::room(n, limit);
    if (!size)
        return unexpected<Error>(size.error());
    std::vector<H3Index> out(*size);
    if (const H3Error e = ::gridPathCells(index(), to.index(), out.data()))
        return detail::fail(e);
    return detail::Access::nonZero<Cell>(out);
}

inline bool Cell::isNeighbor(Cell other) const
{
    if (resolution() != other.resolution()) // an error in C
        return false;
    int out = 0;
    detail::sure(::areNeighborCells(index(), other.index(), &out));
    return out != 0;
}

inline Result<DirectedEdge> Cell::edgeTo(Cell neighbor) const
{
    H3Index out = 0;
    if (const H3Error e = ::cellsToDirectedEdge(index(), neighbor.index(), &out))
        return detail::fail(e);
    return detail::Access::make<DirectedEdge>(out);
}

inline std::vector<DirectedEdge> Cell::edges() const
{
    H3Index out[6] = {};
    detail::sure(::originToDirectedEdges(index(), out));
    return detail::Access::nonZero<DirectedEdge>(out, 6);
}

inline std::vector<Vertex> Cell::vertexes() const
{
    H3Index out[6] = {};
    detail::sure(::cellToVertexes(index(), out));
    return detail::Access::nonZero<Vertex>(out, 6);
}

inline Cell DirectedEdge::origin() const
{
    H3Index out = 0;
    detail::sure(::getDirectedEdgeOrigin(index(), &out));
    return detail::Access::make<Cell>(out);
}

inline Cell DirectedEdge::destination() const
{
    H3Index out = 0;
    detail::sure(::getDirectedEdgeDestination(index(), &out));
    return detail::Access::make<Cell>(out);
}

inline DirectedEdge DirectedEdge::reversed() const
{
    H3Index out = 0;
    detail::sure(::reverseDirectedEdge(index(), &out));
    return DirectedEdge(out);
}

inline Ring DirectedEdge::boundary() const
{
    CellBoundary b{};
    detail::sure(::directedEdgeToBoundary(index(), &b));
    return detail::points(b);
}

inline double DirectedEdge::lengthKm() const { return detail::number(::edgeLengthKm, index()); }
inline double DirectedEdge::lengthM() const { return detail::number(::edgeLengthM, index()); }

inline LatLng Vertex::position() const
{
    ::LatLng c{};
    detail::sure(::vertexToLatLng(index(), &c));
    return LatLng::radians(c.lat, c.lng);
}

// Along the surface of a sphere with the Earth's mean radius. NaN for a point with NaN or infinity.
inline double distanceKm(LatLng a, LatLng b) noexcept
{
    const ::LatLng p{a.latRadians(), a.lngRadians()}, q{b.latRadians(), b.lngRadians()};
    return ::greatCircleDistanceKm(&p, &q);
}
inline double distanceM(LatLng a, LatLng b) noexcept
{
    const ::LatLng p{a.latRadians(), a.lngRadians()}, q{b.latRadians(), b.lngRadians()};
    return ::greatCircleDistanceM(&p, &q);
}

// Replaces every full set of children by its parent, again and again; the order changes. All cells must have one
// resolution and none may repeat. Errors: res_mismatch, duplicate_input. C misses both in some sets and then gives a
// wrong one: six children and a repeated one pass for all seven.
inline Result<std::vector<Cell>> compact(span<const Cell> cells)
{
    for (const Cell& c : cells)
        if (c.resolution() != cells[0].resolution())
            return detail::fail(make_error_code(errc::res_mismatch));
    std::vector<H3Index> in = detail::indexes(cells);
    std::sort(in.begin(), in.end());
    if (std::adjacent_find(in.begin(), in.end()) != in.end())
        return detail::fail(make_error_code(errc::duplicate_input));
    std::vector<H3Index> out(in.size());
    if (const H3Error e = ::compactCells(in.data(), out.data(), static_cast<std::int64_t>(in.size())))
        return detail::fail(e);
    return detail::Access::nonZero<Cell>(out);
}

// The opposite: every cell replaced by its children of one resolution. Errors: res_mismatch (a cell is finer than
// `resolution`, or it is over 15), value_too_large.
inline Result<std::vector<Cell>> uncompact(span<const Cell> cells, int resolution, std::int64_t limit = defaultLimit)
{
    const std::vector<H3Index> in = detail::indexes(cells);
    const auto count = static_cast<std::int64_t>(in.size());
    std::int64_t n = 0;
    if (const H3Error e = ::uncompactCellsSize(in.data(), count, resolution, &n))
        return detail::fail(e);
    const auto size = detail::room(n, limit);
    if (!size)
        return unexpected<Error>(size.error());
    std::vector<H3Index> out(*size);
    if (const H3Error e = ::uncompactCells(in.data(), count, out.data(), n, resolution))
        return detail::fail(e);
    return detail::Access::nonZero<Cell>(out);
}

// The cells whose centre is inside the polygon and outside its holes, in no particular order; none when the polygon has
// no area. Lines are straight in latitude and longitude, not on the globe. As in GeoJSON, a line over 180 degrees of
// longitude goes the other, shorter way, over the antimeridian: give a wide polygon points in between.
// Errors: domain (a ring of fewer than 3 points; one that goes over the antimeridian and also crosses or touches
// longitude 0, as every ring around a pole does; one all on one meridian, such as the "whole world" from -180 to 180),
// latlng_domain, res_domain, value_too_large (over `limit` cells; or, as C looks at every cell in the box around the
// polygon, over `limit` and defaultLimit cells in that box: a long diagonal strip would take hours).
inline Result<std::vector<Cell>> polygonToCells(const Polygon& polygon, int resolution, std::int64_t limit = defaultLimit)
{
    if (resolution < 0 || resolution > 15)
        return detail::fail(make_error_code(errc::res_domain));
    if (polygon.holes.size() >= INT_MAX)
        return detail::fail(make_error_code(errc::domain));
    std::vector<std::vector<::LatLng>> rings(polygon.holes.size() + 1);
    std::vector<GeoLoop> loops(rings.size());
    for (std::size_t i = 0; i < rings.size(); ++i) {
        const Ring& ring = i == 0 ? polygon.outer : polygon.holes[i - 1];
        rings[i].reserve(ring.size());
        for (const LatLng& p : ring) {
            if (!p.isValid())
                return detail::fail(make_error_code(errc::latlng_domain));
            rings[i].push_back({p.latRadians(), p.lngRadians()});
        }
        if (const char* wrong = detail::whatIsWrong(ring))
            return detail::fail(make_error_code(errc::domain), wrong);
        loops[i] = {static_cast<int>(ring.size()), rings[i].data()};
    }
    const GeoPolygon c{loops[0], static_cast<int>(polygon.holes.size()), loops.data() + 1};
    limit = std::clamp<std::int64_t>(limit, 0, INT_MAX);
    const auto inBox = static_cast<std::int64_t>(detail::cellsInBox(polygon.outer, resolution));
    const auto most = std::max<std::int64_t>(limit, defaultLimit);
    if (inBox > most)
        return detail::fail(std::make_error_code(std::errc::value_too_large),
                            "about " + std::to_string(inBox) + " cells in the box around the polygon, the limit is " +
                                std::to_string(most));
    // Not C's polygonToCells: it guesses too little room for a wide polygon and fails. This one gives the same cells
    // where both work.
    std::int64_t n = 0;
    if (const H3Error e = ::maxPolygonToCellsSizeExperimental(&c, resolution, CONTAINMENT_CENTER, &n))
        return detail::fail(e);
    // n may be millions of times the real number (a small polygon by a pole), so it alone is no reason to refuse.
    const std::int64_t size = std::min<std::int64_t>(n, limit);
    std::vector<H3Index> out(static_cast<std::size_t>(size));
    const H3Error e = ::polygonToCellsExperimental(&c, resolution, CONTAINMENT_CENTER, size, out.data());
    if (e == E_MEMORY_BOUNDS && size < n)
        return detail::fail(std::make_error_code(std::errc::value_too_large),
                            "more cells in the polygon than the limit of " + std::to_string(size));
    if (e)
        return detail::fail(e);
    return detail::Access::nonZero<Cell>(out);
}

// The outlines of a set of cells, one polygon for each connected part, the outer rings counter-clockwise. A set around a
// pole, or one that reaches over both longitude 0 and 180, gives a ring that polygonToCells refuses. All cells must have
// one resolution and none may repeat. Errors: res_mismatch, duplicate_input, domain (over INT_MAX cells).
inline Result<std::vector<Polygon>> cellsToPolygons(span<const Cell> cells)
{
    if (cells.size() > INT_MAX)
        return detail::fail(make_error_code(errc::domain));
    const std::vector<H3Index> in = detail::indexes(cells);
    LinkedGeoPolygon list{};
    if (const H3Error e = ::cellsToLinkedMultiPolygon(in.data(), static_cast<int>(in.size()), &list))
        return detail::fail(e); // C has freed its part of the list
    struct Destroy {
        void operator()(LinkedGeoPolygon* p) const noexcept { ::destroyLinkedMultiPolygon(p); }
    };
    const std::unique_ptr<LinkedGeoPolygon, Destroy> guard(&list); // push_back below may throw
    std::vector<Polygon> out;
    for (const LinkedGeoPolygon* p = &list; p; p = p->next) {
        if (!p->first) // the empty set: one polygon without rings
            continue;
        Polygon polygon;
        for (const LinkedGeoLoop* l = p->first; l; l = l->next) {
            Ring ring;
            for (const LinkedLatLng* v = l->first; v; v = v->next)
                ring.push_back(LatLng::radians(v->vertex.lat, v->vertex.lng));
            if (l == p->first)
                polygon.outer = std::move(ring);
            else
                polygon.holes.push_back(std::move(ring));
        }
        out.push_back(std::move(polygon));
    }
    return out;
}

// About the whole grid. Errors of all: res_domain (not 0..15).
inline Result<std::int64_t> cellCount(int resolution)
{
    std::int64_t n = 0;
    if (const H3Error e = ::getNumCells(resolution, &n))
        return detail::fail(e);
    return n;
}
inline Result<std::vector<Cell>> pentagons(int resolution) // 12
{
    std::vector<H3Index> out(static_cast<std::size_t>(::pentagonCount()));
    if (const H3Error e = ::getPentagons(resolution, out.data()))
        return detail::fail(e);
    return detail::Access::nonZero<Cell>(out);
}
inline std::vector<Cell> baseCells() // the 122 cells of resolution 0
{
    std::vector<H3Index> out(static_cast<std::size_t>(::res0CellCount()));
    detail::sure(::getRes0Cells(out.data()));
    return detail::Access::nonZero<Cell>(out);
}

// Averages over all hexagons of a resolution, without the pentagons.
inline Result<double> averageAreaKm2(int resolution) { return detail::average(::getHexagonAreaAvgKm2, resolution); }
inline Result<double> averageAreaM2(int resolution) { return detail::average(::getHexagonAreaAvgM2, resolution); }
inline Result<double> averageEdgeLengthKm(int resolution) { return detail::average(::getHexagonEdgeLengthAvgKm, resolution); }
inline Result<double> averageEdgeLengthM(int resolution) { return detail::average(::getHexagonEdgeLengthAvgM, resolution); }

}} // namespace h3::cxx23 or cxx17

template <>
struct std::hash<h3::Cell> {
    std::size_t operator()(const h3::Cell& c) const noexcept { return std::hash<std::uint64_t>()(c.index()); }
};
template <>
struct std::hash<h3::DirectedEdge> {
    std::size_t operator()(const h3::DirectedEdge& e) const noexcept { return std::hash<std::uint64_t>()(e.index()); }
};
template <>
struct std::hash<h3::Vertex> {
    std::size_t operator()(const h3::Vertex& v) const noexcept { return std::hash<std::uint64_t>()(v.index()); }
};
