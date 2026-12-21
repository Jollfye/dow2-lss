#ifndef LSS_UI_NATIVE_CONTROL_TYPES_H
#define LSS_UI_NATIVE_CONTROL_TYPES_H

namespace lss::ui {

// The engine walks 12-byte elements and receives the vector bounds in ESI.
struct VecElem { const wchar_t* start; unsigned pad[2]; };
struct VecIn { VecElem* begin; VecElem* end; };

}  // namespace lss::ui

#endif
