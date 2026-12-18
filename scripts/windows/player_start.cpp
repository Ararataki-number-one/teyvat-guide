// Double-click entry point for the portable player's Edge/Browser app, with no console.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
#include <vector>

namespace {
constexpr wchar_t name[]=L"荒泷派 · 至冬宝箱助手";
int fail(const wchar_t *message) {
    MessageBoxW(nullptr,message,name,MB_OK|MB_ICONINFORMATION);
    return 1;
}
bool regular(const std::wstring &p) {
    const DWORD attributes=GetFileAttributesW(p.c_str());
    return attributes!=INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    std::vector<wchar_t> path(32768);
    DWORD n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if (!n || n>=path.size()) return fail(L"没能找到宝箱助手。请重新完整解压，再打开。");
    const std::wstring self(path.data(),n);
    auto slash=self.find_last_of(L"\\/");
    if (slash==std::wstring::npos) return fail(L"请从解压后的文件夹打开宝箱助手。");
    const auto root=self.substr(0,slash+1);
    const auto py=root+L"runtime-python\\pythonw.exe", ui=root+L"launcher.py";
    if (!regular(py) || !regular(ui)) return fail(L"文件还没解压完整。请先解压整个压缩包，再双击打开。");
    const std::wstring cmd=L"\""+py+L"\" -I -B -X utf8 \""+ui+L"\"";
    auto args=std::vector<wchar_t>(cmd.begin(),cmd.end());
    args.push_back(L'\0');
    STARTUPINFOW start{};
    start.cb=sizeof(start);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(py.c_str(),args.data(),nullptr,nullptr,FALSE,0,nullptr,root.c_str(),&start,&child))
        return fail(L"宝箱助手没有打开。请先试试同一文件夹里的备用启动脚本。");
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return 0;
}
