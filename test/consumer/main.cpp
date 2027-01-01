#ifdef _WIN32
#include <windows.h> // without NOMINMAX on purpose: its min/max macros must not break h3.hpp
#endif
#include <h3.hpp>

int main()
{
    const auto cell = h3::Cell::at(h3::LatLng::degrees(40.689167, -74.044444), 10);
    if (!cell)
        return 1;
    const auto disk = cell->disk(1);
    return disk && disk->size() == 7 && cell->toString() == "8a2a1072b59ffff" ? 0 : 1;
}
