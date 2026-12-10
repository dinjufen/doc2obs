#pragma once
#include "wire.hpp"
#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
namespace fs = std::filesystem;
struct Handle
{
    HANDLE value = nullptr;
    Handle() = default;
    explicit Handle(HANDLE h) : value(h)
    {
    }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    ~Handle()
    {
        reset();
    }
    void reset(HANDLE h = nullptr)
    {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
        value = h;
    }
};
inline void check(BOOL ok, const char *what)
{
    if (!ok)
        throw std::runtime_error(std::string(what) + " (Win32 " + std::to_string(GetLastError()) + ")");
}
inline std::wstring quote(const std::wstring &arg)
{
    std::wstring result = L"\"";
    unsigned slashes = 0;
    for (wchar_t c : arg)
    {
        if (c == L'\\')
        {
            ++slashes;
            continue;
        }
        result.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        slashes = 0;
        result += c;
    }
    result.append(2 * slashes, L'\\');
    return result + L'"';
}
struct Child
{
    Handle process, input, output;
    void start(const fs::path &exe, const std::vector<std::wstring> &args, HANDLE job, HANDLE error)
    {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        Handle readIn, writeOut;
        check(CreatePipe(&readIn.value, &input.value, &sa, 0), "input pipe");
        check(CreatePipe(&output.value, &writeOut.value, &sa, 0), "output pipe");
        check(SetHandleInformation(input.value, HANDLE_FLAG_INHERIT, 0), "input flags");
        check(SetHandleInformation(output.value, HANDLE_FLAG_INHERIT, 0), "output flags");
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = readIn.value;
        si.StartupInfo.hStdOutput = writeOut.value;
        si.StartupInfo.hStdError = error;
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<char> storage(bytes);
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        check(InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &bytes), "attribute list");
        struct Cleanup
        {
            LPPROC_THREAD_ATTRIBUTE_LIST p;
            ~Cleanup()
            {
                DeleteProcThreadAttributeList(p);
            }
        } cleanup{si.lpAttributeList};
        HANDLE handles[] = {readIn.value, writeOut.value, error};
        check(UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
                                        sizeof(handles), nullptr, nullptr),
              "child handles");
        auto cmd = quote(exe.wstring());
        for (auto &a : args)
            cmd += L" " + quote(a);
        PROCESS_INFORMATION pi{};
        check(CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                             exe.parent_path().c_str(), &si.StartupInfo, &pi),
              "launch child");
        process.reset(pi.hProcess);
        Handle thread(pi.hThread);
        if (!AssignProcessToJobObject(job, process.value))
        {
            auto code = GetLastError();
            TerminateProcess(process.value, 1);
            SetLastError(code);
            check(FALSE, "assign job");
        }
        if (ResumeThread(thread.value) == DWORD(-1))
        {
            TerminateProcess(process.value, 1);
            check(FALSE, "resume child");
        }
    }
};
