<p align="center">
  <img width="426" src="docs/logo.svg" alt="h3-cpp: hexagon maps for modern C++">
</p>

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-17%20%7C%2023-38bdf8?style=flat-square" alt="C++17 and C++23">
  <img src="https://img.shields.io/badge/H3-4.6.0-c084fc?style=flat-square" alt="H3 4.6.0">
  <img src="https://img.shields.io/badge/wrapper-one%20header-0ea5e9?style=flat-square" alt="the wrapper is one header">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-3fb950?style=flat-square" alt="MIT license"></a>
</p>

<p align="center">
  <a href="#-quick-start">Quick start</a> ·
  <a href="#-api">API</a> ·
  <a href="#-errors">Errors</a> ·
  <a href="#-differences-from-the-c-api">Differences from C</a>
</p>

<h1></h1>

<img align="right" width="50%" src="docs/typed.svg" alt="The same job: 23 lines in C, 6 with h3-cpp">

**The H3 you know, without the pain of C.**

A small C++17/C++23 wrapper for [H3](https://github.com/uber/h3) 4.6.0, the C library that divides the Earth into a grid of hexagons in 16 resolutions.

- **Easy:** results come as a `std::vector`, and degrees or radians are always in the code.
- **Safe:** a cell, an edge and a vertex are different types, not a plain `uint64_t`, and they always hold a correct index.
- **Clear:** errors are values (`std::expected`), or exceptions with `h3::orThrow`.
- **Small:** one header, C++17 or C++23.
- **Tested:** against the C library, bit by bit, in every resolution.

<br clear="right">

## 🚀 Quick start

### Step 1. Add it to your project

<details>
<summary><b>As a subfolder</b></summary>
<br>

```cmake
add_subdirectory(h3-cpp)
target_link_libraries(my_app PRIVATE h3_cpp::h3_cpp)
```

</details>

<details>
<summary><b>As an installed package</b></summary>
<br>

First `cmake --install build --prefix <folder>`, then:

```cmake
find_package(h3_cpp CONFIG REQUIRED) # with -DCMAKE_PREFIX_PATH=<folder>
target_link_libraries(my_app PRIVATE h3_cpp::h3_cpp)
```

The install puts `h3api.h` and the two C++17 headers in the subfolder `h3_cpp`, and the C library as `h3_cpp_c`, so it does not overwrite the files of a system H3.

</details>

### Step 2. Use it

```cpp
#include <h3.hpp>
#include <iostream>

int main()
{
    const auto liberty = h3::LatLng::degrees(40.689167, -74.044444);
    const auto cell = h3::Cell::at(liberty, 10); // resolution 0 (the biggest cells) to 15
    if (!cell) {
        std::cerr << "at: " << cell.error().message << '\n';
        return 1;
    }
    std::cout << cell->toString() << ", " << cell->areaM2() << " m2\n"; // 8a2a1072b59ffff

    const auto around = cell->disk(2); // the cell and all cells up to 2 steps from it, the nearest first
    if (!around)
        return 1;
    for (const h3::Cell& c : *around)
        std::cout << c.toString() << ' ' << h3::distanceM(liberty, c.center()) << " m\n";
}
```

A polygon to cells and back, here with exceptions (`orThrow` throws `std::system_error`):

```cpp
h3::Polygon area;
area.outer = {h3::LatLng::degrees(52.20, 20.95), h3::LatLng::degrees(52.20, 21.05),
              h3::LatLng::degrees(52.26, 21.05), h3::LatLng::degrees(52.26, 20.95)};

const std::vector<h3::Cell> cells = h3::orThrow(h3::polygonToCells(area, 9));
const std::vector<h3::Cell> fewer = h3::orThrow(h3::compact(cells)); // full groups of seven replaced by the parent
const std::vector<h3::Polygon> outlines = h3::orThrow(h3::cellsToPolygons(cells));
```

## 📖 API

Everything is in the namespace `h3`. `Result<T>` is `std::expected<T, h3::Error>`, `Ring` is `std::vector<LatLng>`, and `Polygon` has the fields `outer` (`Ring`) and `holes` (`std::vector<Ring>`).

| `LatLng` | What it does |
|---|---|
| `LatLng::degrees(lat, lng)`, `LatLng::radians(lat, lng)` | A point. There is no other constructor, so the unit is always in the code. |
| `latDegrees()`, `lngDegrees()`, `latRadians()`, `lngRadians()` | The coordinates in the given unit. |
| `isValid()` | Latitude in ±90°, longitude in ±180°, no NaN and no infinity. |

| `Cell`, `DirectedEdge`, `Vertex` | What it does |
|---|---|
| `T::fromIndex(uint64)`, `T::parse(text)` | From a number or from hexadecimal text. A wrong index is an error. |
| `index()`, `toString()`, `resolution()` | The number, the text, the resolution. |
| `T::isValid(uint64)` | Only a check. |
| `==`, `<` and the rest, `std::hash` | For `std::set`, `std::unordered_map` and sorting. |

| `Cell` | What it does |
|---|---|
| `Cell::at(point, resolution)` | The cell in which the point is. |
| `center()`, `boundary()` | The center and the outline (5–10 points, counterclockwise). |
| `areaKm2()`, `areaM2()`, `baseCell()`, `isPentagon()` | The area, the number of the base cell (0–121), is it a pentagon. |
| `parent(res)`, `centerChild(res)`, `children(res)`, `childrenCount(res)` | The parent, the middle child, all children and their number. |
| `disk(k)`, `diskDistances(k)`, `ring(k)` | Cells up to `k` steps, the same with distances, cells exactly `k` steps away. |
| `distance(cell)`, `path(cell)` | The number of steps, and a line of cells with both ends. |
| `isNeighbor(cell)`, `edgeTo(cell)`, `edges()`, `vertexes()` | Is it a neighbor, the edge to a neighbor, 6 edges and 6 vertexes (a pentagon: 5). |

| The rest | What it does |
|---|---|
| `DirectedEdge`: `origin()`, `destination()`, `reversed()`, `boundary()`, `lengthKm()`, `lengthM()` | The border of two neighbors, seen from one of them. |
| `Vertex`: `position()` | A corner shared by three cells; the same index from each of them. |
| `polygonToCells(polygon, res)` | Cells whose center is in the polygon and outside the holes. |
| `cellsToPolygons(cells)` | The outlines of a set of cells, one polygon for each connected part. |
| `compact(cells)`, `uncompact(cells, res)` | Replaces full sets of children with the parent, and the other way round. |
| `distanceKm(a, b)`, `distanceM(a, b)` | The distance of two points on the surface of the sphere. |
| `averageAreaKm2(res)`, `averageAreaM2(res)`, `averageEdgeLengthKm(res)`, `averageEdgeLengthM(res)` | Averages for the hexagons of a resolution. |
| `cellCount(res)`, `pentagons(res)`, `baseCells()` | The number of cells, 12 pentagons, 122 cells of resolution 0. |
| `orThrow(result)` | Returns the value or throws `std::system_error` with the same code. |

<details>
<summary><b>Good to know: valid indexes, limits, loops</b></summary>
<br>

- **`Cell`, `DirectedEdge` and `Vertex` always hold a correct index.** So they have no default constructor (for "no cell" there is `std::optional<h3::Cell>`), and `center()` or `areaKm2()` return a value, not a `Result`.
- **A limit of the result.** `children`, `disk`, `diskDistances`, `ring`, `path`, `uncompact` and `polygonToCells` have a last parameter `limit`, by default `h3::defaultLimit` = 10 million cells (80 MB). One cell can have 4.7 trillion children. Over the limit there is the error `std::errc::value_too_large`, before the wrapper allocates memory. You cannot get more than `INT_MAX` cells (16 GB) with any limit. For `ring` the whole disk counts.
- **The limit in `polygonToCells`.** There is an error when the polygon has more than `limit` cells. But C looks at every cell in the rectangle around the polygon, so there is also an error when this rectangle has more than `limit` and also more than 10 million of them. Without this a long diagonal strip would take hours. A bigger `limit` allows a longer calculation.
- **A loop over the result.** Do not write `for (auto& c : *cell.disk(1))`: the vector disappears before the loop starts, in some compilers (MSVC 19.40) also in C++23. Use a named variable, as in the example, or `for (auto& c : h3::orThrow(cell.disk(1)))`.

</details>

## 🔷 Polygons

- Sides are straight in geographic coordinates, not on the sphere. Do not repeat the first point at the end.
- A side longer than 180° of longitude goes the other, shorter way, across the antimeridian, as in GeoJSON. So a rectangle from −120° to 120° is 120° on the Pacific side. Add points in between to a wider polygon.
- A ring that crosses the 180° meridian and also crosses the 0° meridian or has a point on it is the error `domain`, because C silently loses some of its cells. Split such a polygon in two. This is also true for every ring around a pole. Points on 180° alone are fine, so a ring with points at the pole gives a polar cap: (60, −180), (60, −60), (60, 60), (60, 180), (90, 180), (90, 0), (90, −180).
- The whole Earth is `h3::uncompact(h3::baseCells(), res)`. A rectangle from −180° to 180° without points in between is the error `domain`, because both its sides are on the same meridian. C silently returns zero cells for it.
- For cells around a pole or very close to it, `cellsToPolygons` can give a ring that `polygonToCells` does not accept, and for the whole Earth 8 triangles.

## 🚨 Errors

`result.error()` is `h3::Error { std::error_code code; std::string message; }`. `code` has the value of the `E_*` code from C and the category `h3::category()` with the name `"h3"`; compare it with `h3::errc`: `e.code == h3::errc::res_domain`. `message` is the text from `describeH3Error`, or a more exact one when the wrapper itself found the error.

| Code | When |
|---|---|
| `errc::res_domain` | a resolution outside 0–15; children in a resolution smaller than the cell |
| `errc::latlng_domain` | latitude over 90°, longitude over 180°, NaN, infinity |
| `errc::cell_invalid`, `dir_edge_invalid`, `vertex_invalid` | `fromIndex` or `parse` with a wrong index |
| `errc::failed` | `parse` with a text that is not a hexadecimal number; `distance` and `path` when H3 cannot calculate it |
| `errc::res_mismatch` | cells of different resolutions; a parent in a resolution bigger than the cell |
| `errc::duplicate_input` | a repeated cell in `compact` or `cellsToPolygons` |
| `errc::not_neighbors` | `edgeTo` to a cell that is not a neighbor |
| `errc::domain` | a negative `k`; a wrong ring of a polygon |
| `errc::memory_alloc` | H3 did not get memory |
| `std::errc::value_too_large` | a result over `limit`; in `polygonToCells` also a too big rectangle around the polygon |

The other codes are in `h3::errc` to make it complete. `distance` and `path` work only when both cells are in the same or in neighboring base cells and no pentagon is between them. If not, there is an error, never a wrong number.

## 🔍 Differences from the C API

The test compares the wrapper with raw C: the same indexes and numbers bit by bit, or the same error code. For each resolution it takes 12 pentagons with their neighbors, one cell from each of the 122 base cells and random points, together with 300 thousand good and broken indexes, 1500 polygons with a hole and 300 sets of cells. The differences below are there on purpose. They are fixes:

<details>
<summary><b>Show all 10 differences</b></summary>
<br>

1. **A wrong index does not get into a `Cell`, `DirectedEdge` or `Vertex`.** C goes on with it and can return nonsense.
2. **`parse` accepts only hexadecimal digits.** C also accepts spaces, `0x` and any text after the number.
3. **Coordinates outside ±90° and ±180° are an error.** C accepts every finite number, so degrees given in place of radians silently give a cell in another place.
4. **A too big result is an error before the memory is allocated.** `polygonToCells` can first find `limit` cells.
5. **`isNeighbor` for different resolutions is `false`,** not an error.
6. **`compact` always finds repeated cells and different resolutions.** For six children and one repeated, C returns the parent, so it adds an area that was not there.
7. **A ring with fewer than 3 points, all on one meridian, or crossing 180° and touching 0° (so also every ring around a pole) is an error.** C returns zero cells or wrong cells.
8. **`polygonToCells` works for wide polygons.** The C function with this name estimates too little space for them and returns an error, so the wrapper uses `polygonToCellsExperimental`. Where both work, they give the same cells.
9. **`disk`, `diskDistances` and `ring` near a pentagon** go ring by ring, from the nearest cells. There C goes `k` calls deep and slows down like `k`³ (`k` = 320: about 7 s).
10. **A `ring` with a size close to the whole grid returns good cells.** C only checks if the way around the ring ends where it started, and this also happens with several pentagons inside (in resolution 1 from `k` = 12). Then it silently returns wrong cells.

</details>

## 🔧 For developers

<details>
<summary><b>Build and test</b></summary>
<br>

You need CMake 3.24 or newer and a compiler with C++17 or newer. CMake downloads H3 with FetchContent (git, the release tag from the first `GIT_TAG` in `CMakeLists.txt`) and builds a static library without programs, benchmarks and documentation. It also downloads two headers that replace missing types in C++17: [tl::expected](https://github.com/TartanLlama/expected) v1.3.1 and [span-lite](https://github.com/martinmoene/span-lite) v0.11.0. C++23 does not use them.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
```

```powershell
cmake --build build --config Release
```

```powershell
ctest --test-dir build -C Release --output-on-failure
```

</details>

<details>
<summary><b>CI</b></summary>
<br>

- **CI** (`.github/workflows/ci.yml`) builds the project and runs the tests on every push to `main` and every PR: GCC and Clang on Ubuntu, MSVC on Windows, in Debug and Release (C++23), GCC in C++17, and GCC with ASan and UBSan (leaks, double free, access outside a buffer, undefined behavior). After the tests it installs the package and builds `test/consumer` with `find_package`, like another project would.
- **Upstream** (`.github/workflows/upstream.yml`) checks every Monday if there is a newer H3 release tag. If yes, it updates the first `GIT_TAG`, builds, runs the tests and opens an issue `Upstream <tag>: tests passed/failed` with the result and a ready change for `CMakeLists.txt` (one issue for each release). You can also start it by hand (Actions → Upstream → Run workflow).

</details>

## 🚧 Limits

- `h3api.h` has its own type `LatLng` (in radians) in the global namespace. So after `using namespace h3;` the name `LatLng` alone is ambiguous: write `h3::LatLng`.
- Not supported: local IJ coordinates, faces of the icosahedron, the position of a child in its parent, building a cell from digits, and the modes "the whole cell inside" and "the cell touches the polygon".
- `std::vector` throws `std::bad_alloc` when there is no memory for the result.

## 📄 License

H3 uses the Apache 2.0 license and is linked statically here: add its files `LICENSE` and `NOTICE` (they are in the H3 source) to a program that you distribute. The wrapper itself uses the MIT license (file `LICENSE`). The two C++17 headers installed with the package have their own licenses: tl::expected CC0, span-lite Boost Software License 1.0.

---

🤖 AI model used: Claude Opus 5.6 eXtra
