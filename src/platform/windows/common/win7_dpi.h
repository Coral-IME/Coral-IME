#ifndef CORAL_SRC_PLATFORM_WINDOWS_COMMON_WIN7_DPI_H_INCLUDED
#define CORAL_SRC_PLATFORM_WINDOWS_COMMON_WIN7_DPI_H_INCLUDED

#include <windows.h>

namespace coral::win32::win7 {

// 自有窗口使用系统 DPI。TSF 运行在第三方宿主中，沿用宿主的坐标空间，
// 不修改宿主进程或线程的 DPI 感知级别。
inline UINT system_dpi()
{
    const HDC screen = ::GetDC(nullptr);
    if (!screen) return 96;
    const int dpi = ::GetDeviceCaps(screen, LOGPIXELSX);
    ::ReleaseDC(nullptr, screen);
    return dpi > 0 ? static_cast<UINT>(dpi) : 96u;
}

inline UINT WINAPI window_dpi(HWND)
{
    return system_dpi();
}

// 旧宿主可能处于坐标虚拟化模式。只在发送给独立渲染器前转换，
// 保留进程内窗口的逻辑坐标。任一端点转换失败都沿用完整原矩形。
inline RECT physical_anchor(HWND source, RECT anchor)
{
    if (!source || ::IsProcessDPIAware()) return anchor;
    POINT first{anchor.left, anchor.top};
    POINT last{anchor.right, anchor.bottom};
    if (!::LogicalToPhysicalPoint(source, &first) || !::LogicalToPhysicalPoint(source, &last))
        return anchor;
    return {first.x, first.y, last.x, last.y};
}

} // 命名空间 coral::win32::win7 结束

#endif
