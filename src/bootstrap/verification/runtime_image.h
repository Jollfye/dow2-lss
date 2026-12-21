#ifndef LSS_BOOTSTRAP_RUNTIME_IMAGE_H
#define LSS_BOOTSTRAP_RUNTIME_IMAGE_H

#include <windows.h>

namespace lss_bootstrap {

// Keeps the verified file open without write/delete sharing until bootstrap
// finishes; all paths supplied to these methods are UTF-16 Win32 paths.
class VerifiedImage {
public:
    VerifiedImage();
    ~VerifiedImage();
    bool Open(const wchar_t* path, const char* sha256, unsigned expected_size,
              bool require_dll);
    bool MatchesPath(const wchar_t* path) const;
    bool MatchesMappedImage(HANDLE process, HMODULE module) const;
private:
    VerifiedImage(const VerifiedImage&);
    VerifiedImage& operator=(const VerifiedImage&);
    HANDLE file_;
    BY_HANDLE_FILE_INFORMATION identity_;
};

bool FullPath(const wchar_t* input, wchar_t* output, DWORD capacity);
bool RuntimePathForGame(const wchar_t* game, const wchar_t* runtime);
bool RunningGameMatches(HANDLE process, const wchar_t* expected_path,
                        const VerifiedImage& image);

// Counts the exact leaf in the held process, returning false if enumeration or
// a module path is unreadable, truncated or ambiguous.
bool FindRuntimeModule(HANDLE process, unsigned* count, HMODULE* module,
                       wchar_t* actual_path, DWORD capacity);

} // namespace lss_bootstrap
#endif
