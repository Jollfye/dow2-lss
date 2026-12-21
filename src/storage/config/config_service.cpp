#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include "config_service.h"
#include "../../utils/windows_sha256.h"
#include "settings_codec.h"
#include <windows.h>
#include <winternl.h>
#include <wincrypt.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include <wchar.h>
#include <new>

#ifndef CALG_SHA_256
#define CALG_SHA_256 0x0000800Cu
#endif

#ifdef LSS_CONFIG_VERIFICATION
extern "C" unsigned LssConfigVerifyPoint(unsigned);
#endif

namespace {
bool ReadBoundedHandle(HANDLE h, unsigned char* buf, unsigned cap, unsigned* got, bool strict) {
    if (strict) {
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle(h,&info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))) return false;
    }
    DWORD total=0; bool ok=true;
    for (;;) {
        if (total>=cap) {
            char probe=0; DWORD one=0;
            const bool read=ReadFile(h,&probe,1u,&one,0)!=0;
            if ((strict && !read) || (read && one)) ok=false;
            break;
        }
        DWORD n=0;
        if (!ReadFile(h,buf+total,cap-total,&n,0)) { ok=false; break; }
        if (!n) break;
        total+=n;
    }
    if (got) *got=static_cast<unsigned>(total);
    return ok;
}
}

// Shared bounded read and write primitives for the profile store.
namespace lss::ui {
bool ReadWholeFileA_(const char* path, unsigned char* buf, unsigned cap, unsigned* got) {
    if (got) *got=0u;
    if (!path || !*path || !buf) return false;
    HANDLE h=CreateFileA(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,0,OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL,0);
    if (h==INVALID_HANDLE_VALUE) return false;
    const bool ok=ReadBoundedHandle(h,buf,cap,got,false); CloseHandle(h); return ok;
}
bool WriteWholeFileA_(const char* path, const unsigned char* buf, unsigned len) {
    if (!path || !*path) return false;
    HANDLE h=CreateFileA(path,GENERIC_WRITE,0,0,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,0);
    if (h==INVALID_HANDLE_VALUE) return false;
    DWORD wrote=0; const bool ok=!len || (WriteFile(h,buf,len,&wrote,0) && wrote==len);
    if (ok) FlushFileBuffers(h);
    CloseHandle(h); return ok;
}
} // namespace lss::ui

namespace lss {
namespace {
enum PathState { PATH_ABSENT, PATH_FILE, PATH_UNSAFE, PATH_ERROR };
bool Wide(const char* value, wchar_t* out, unsigned cap) {
    return value && MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value,-1,out,static_cast<int>(cap))>0;
}
struct Buffers {
    unsigned char* data;
    explicit Buffers(unsigned count) : data(static_cast<unsigned char*>(
        HeapAlloc(GetProcessHeap(),0,static_cast<SIZE_T>(count)*kSettingsReadMax))) {}
    ~Buffers() { if (data) HeapFree(GetProcessHeap(),0,data); }
    unsigned char* at(unsigned index) { return data+index*kSettingsReadMax; }
private:
    Buffers(const Buffers&);
    Buffers& operator=(const Buffers&);
};

// No relative, device, ADS or dot-segment path is accepted. DirectoryCustody
// checks and holds every parent before any pathname-based operation.
bool SafePath(const char* path, const char* leaf) {
    if (!path || !*path || !leaf) return false;
    if (strlen(path)>=kSettingsPathMax) return false;
    wchar_t input[kSettingsPathMax], leaf_w[kSettingsPathMax];
    if (!Wide(path,input,kSettingsPathMax) || !Wide(leaf,leaf_w,kSettingsPathMax)) return false;
    const unsigned n=static_cast<unsigned>(wcslen(input)); if (n<4u) return false;
    const bool drive=((input[0]>=L'A' && input[0]<=L'Z') || (input[0]>=L'a' && input[0]<=L'z')) &&
                     input[1]==L':' && input[2]==L'\\';
    const bool unc=input[0]==L'\\' && input[1]==L'\\' && input[2]!=L'?' && input[2]!=L'.';
    if (!drive && !unc) return false;
    for (unsigned i=0u; i<n; ++i)
        if (input[i]<L' ' || input[i]==L'/' || input[i]==L'*' || input[i]==L'?' ||
            input[i]==L'<' || input[i]==L'>' || input[i]==L'|' ||
            (input[i]==L':' && !(drive && i==1u))) return false;
    wchar_t full[kSettingsPathMax];
    const DWORD length=GetFullPathNameW(input,kSettingsPathMax,full,0);
    if (!length || length>=kSettingsPathMax || lstrcmpiW(full,input)!=0) return false;
    const wchar_t* last=wcsrchr(full,L'\\');
    if (!last || lstrcmpiW(last+1,leaf_w)!=0) return false;
    unsigned start=drive ? 3u : 2u;
    if (unc) {
        const wchar_t* server=wcschr(full+2,L'\\'); if (!server || server==full+2) return false;
        const wchar_t* share=wcschr(server+1,L'\\'); if (!share || share==server+1) return false;
        if (server[-1]==L' ' || server[-1]==L'.' || share[-1]==L' ' || share[-1]==L'.') return false;
        start=static_cast<unsigned>(share-full)+1u;
    }
    for (unsigned i=start; i<n; ++i) if (full[i]==L'\\') {
        if (i==start || full[i-1u]==L' ' || full[i-1u]==L'.') return false;
    }
    return true;
}

// One-component, directory-handle-relative opens avoid reparsing a checked
// pathname. Both flags fail closed on a reparse encountered by the open.
typedef NTSTATUS (NTAPI *NtCreateFileFn)(PHANDLE,ACCESS_MASK,POBJECT_ATTRIBUTES,
    PIO_STATUS_BLOCK,PLARGE_INTEGER,ULONG,ULONG,ULONG,ULONG,PVOID,ULONG);
NTSTATUS OpenRelative(HANDLE parent, const wchar_t* leaf, ACCESS_MASK access, ULONG share,
                      ULONG disposition, ULONG options, HANDLE* output) {
    if (!leaf || !*leaf || wcschr(leaf,L'\\') || wcschr(leaf,L'/') || wcschr(leaf,L':') || !output)
        return static_cast<NTSTATUS>(0xC000000Du);
    const size_t length=wcslen(leaf);
    if (length>=kSettingsPathMax+32u) return static_cast<NTSTATUS>(0xC000000Du);
    const NtCreateFileFn create=reinterpret_cast<NtCreateFileFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtCreateFile"));
    if (!create) return static_cast<NTSTATUS>(0xC0000002u);
    UNICODE_STRING name={}; name.Buffer=const_cast<PWSTR>(leaf);
    name.Length=static_cast<USHORT>(length*sizeof(wchar_t)); name.MaximumLength=name.Length;
    OBJECT_ATTRIBUTES object={}; object.Length=sizeof(object); object.RootDirectory=parent;
    object.ObjectName=&name; object.Attributes=OBJ_CASE_INSENSITIVE|OBJ_DONT_REPARSE;
    IO_STATUS_BLOCK io={}; HANDLE h=INVALID_HANDLE_VALUE;
    const NTSTATUS result=create(&h,access|SYNCHRONIZE,&object,&io,0,FILE_ATTRIBUTE_NORMAL,share,
        disposition,options|FILE_SYNCHRONOUS_IO_NONALERT|FILE_OPEN_REPARSE_POINT,0,0);
    if (result>=0) *output=h;
    return result;
}
bool WideLeaf(const char* path, wchar_t* leaf, unsigned cap) {
    const char* slash=path ? strrchr(path,'\\') : 0;
    return slash && slash[1] && Wide(slash+1,leaf,cap);
}
bool IsRealDirectory(HANDLE h) {
    BY_HANDLE_FILE_INFORMATION info;
    return h!=INVALID_HANDLE_VALUE && GetFileInformationByHandle(h,&info) &&
           (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) && !(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT);
}

// Each directory is opened relative to its held predecessor without following
// reparses. Held child handles make checked ancestors nonempty and nonrenamable.
class DirectoryCustody {
public:
    DirectoryCustody() : count_(0u) {}
    ~DirectoryCustody() { while (count_) CloseHandle(handles_[--count_]); }
    bool Acquire(const char* path, const char* leaf, bool* missing_parent=0) {
        if (missing_parent) *missing_parent=false;
        if (!SafePath(path,leaf)) return false;
        wchar_t full[kSettingsPathMax];
        if (!Wide(path,full,kSettingsPathMax)) return false;
        const unsigned n=static_cast<unsigned>(wcslen(full));
        const bool drive=full[1]==L':';
        unsigned root=3u;
        if (!drive) {
            const wchar_t* server=wcschr(full+2,L'\\');
            const wchar_t* share=server ? wcschr(server+1,L'\\') : 0;
            if (!share) return false;
            root=static_cast<unsigned>(share-full)+1u;
        }
        const wchar_t saved=full[root]; full[root]=0;
        const bool root_ok=HoldRoot(full); full[root]=saved;
        if (!root_ok) return false;
        unsigned start=root;
        for (unsigned i=root; i<n; ++i) if (full[i]==L'\\') {
            full[i]=0; const bool ok=HoldRelative(full+start,missing_parent); full[i]=L'\\'; start=i+1u;
            if (!ok) return false;
        }
        return true;
    }
    HANDLE Parent() const { return count_ ? handles_[count_-1u] : INVALID_HANDLE_VALUE; }
    // The installed path is <root>\\LSS\\LSS.ini. Other paths are supported
    // for isolated callers and use their checked parent as their mutex root.
    HANDLE MutexRoot(const char* path) const {
        if (!count_ || !path) return INVALID_HANDLE_VALUE;
        const char* leaf=strrchr(path,'\\');
        if (!leaf || leaf==path) return INVALID_HANDLE_VALUE;
        const char* parent=leaf;
        while (parent>path && parent[-1]!='\\') --parent;
        if (leaf-parent==3 && (parent[0]=='L' || parent[0]=='l') &&
            (parent[1]=='S' || parent[1]=='s') && (parent[2]=='S' || parent[2]=='s'))
            return count_>=2u ? handles_[count_-2u] : INVALID_HANDLE_VALUE;
        return handles_[count_-1u];
    }
private:
    bool HoldRoot(const wchar_t* path) {
        if (count_ >= kSettingsPathMax) return false;
        HANDLE h=CreateFileW(path,FILE_LIST_DIRECTORY|FILE_TRAVERSE|FILE_READ_ATTRIBUTES,
                             FILE_SHARE_READ|FILE_SHARE_WRITE,0,
                             OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,0);
        if (!IsRealDirectory(h)) { if (h!=INVALID_HANDLE_VALUE) CloseHandle(h); return false; }
        handles_[count_++]=h; return true;
    }
    bool HoldRelative(const wchar_t* name, bool* missing_parent) {
        if (!count_ || count_>=kSettingsPathMax) return false;
        HANDLE h=INVALID_HANDLE_VALUE;
        const NTSTATUS result=OpenRelative(handles_[count_-1u],name,
            FILE_LIST_DIRECTORY|FILE_TRAVERSE|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
            FILE_OPEN,FILE_DIRECTORY_FILE,&h);
        if (missing_parent && (result==static_cast<NTSTATUS>(0xC0000034u) ||
                               result==static_cast<NTSTATUS>(0xC000003Au)))
            *missing_parent=true;
        if (result<0 || !IsRealDirectory(h)) { if (h!=INVALID_HANDLE_VALUE) CloseHandle(h); return false; }
        handles_[count_++]=h; return true;
    }
    HANDLE handles_[kSettingsPathMax]; unsigned count_;
    DirectoryCustody(const DirectoryCustody&);
    DirectoryCustody& operator=(const DirectoryCustody&);
};

class OwnedHandle {
public:
    OwnedHandle() : value(INVALID_HANDLE_VALUE) {}
    ~OwnedHandle() { Close(); }
    void Close() { if (value!=INVALID_HANDLE_VALUE) { CloseHandle(value); value=INVALID_HANDLE_VALUE; } }
    HANDLE value;
private:
    OwnedHandle(const OwnedHandle&);
    OwnedHandle& operator=(const OwnedHandle&);
};

bool FileId(HANDLE h, bool directory, SettingsFileId* id) {
    BY_HANDLE_FILE_INFORMATION info;
    if (!id || h==INVALID_HANDLE_VALUE || GetFileType(h)!=FILE_TYPE_DISK ||
        !GetFileInformationByHandle(h,&info) ||
        (info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) ||
        ((info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0)!=directory ||
        (!directory && info.nNumberOfLinks!=1u) || !(info.nFileIndexHigh || info.nFileIndexLow)) return false;
    id->volume=info.dwVolumeSerialNumber; id->file_high=info.nFileIndexHigh; id->file_low=info.nFileIndexLow;
    return true;
}
bool SameId(const SettingsFileId& a, const SettingsFileId& b) {
    return a.volume==b.volume && a.file_high==b.file_high && a.file_low==b.file_low;
}
bool KnownId(const SettingsFileId& id) { return id.file_high || id.file_low; }
bool ZeroId(const SettingsFileId& id) { return !id.volume && !id.file_high && !id.file_low; }

// The installer uses this exact root-identity name. Acquisition is nonblocking;
// recursive acquisition on the installer's owner thread is released once.
class ConfigurationMutex {
public:
    ConfigurationMutex() : mutex_(0), owner_(0) {}
    ~ConfigurationMutex() { Close(); }
    bool Acquire(HANDLE root) {
        SettingsFileId id={}; if (mutex_ || !FileId(root,true,&id)) return false;
        char name[128];
        const int n=snprintf(name,sizeof(name),"Global\\LSSPortable_%08lX_%08lX%08lX",
            static_cast<unsigned long>(id.volume),static_cast<unsigned long>(id.file_high),
            static_cast<unsigned long>(id.file_low));
        if (n<=0 || static_cast<unsigned>(n)>=sizeof(name)) return false;
        HANDLE mutex=CreateMutexA(0,FALSE,name); if (!mutex) return false;
        const DWORD result=WaitForSingleObject(mutex,0);
        if (result!=WAIT_OBJECT_0 && result!=WAIT_ABANDONED) { CloseHandle(mutex); return false; }
        HANDLE owner=0;
        if (!DuplicateHandle(GetCurrentProcess(),GetCurrentThread(),GetCurrentProcess(),&owner,
                             0,FALSE,DUPLICATE_SAME_ACCESS)) {
            ReleaseMutex(mutex); CloseHandle(mutex); return false;
        }
        mutex_=mutex; owner_=owner; return true;
    }
    bool IsOwner() const {
        return mutex_ && owner_ && WaitForSingleObject(owner_,0)==WAIT_TIMEOUT &&
               GetThreadId(owner_)==GetCurrentThreadId();
    }
    void Close() {
        // A wrong thread cannot release a mutex. Keep this handle open while
        // its owner might still be alive, so a last-handle close cannot create
        // a second object with the same name. This exceptional handle is left
        // to process teardown; artifacts remain for explicit recovery.
        if (mutex_) {
            const bool released=IsOwner() && ReleaseMutex(mutex_)!=0;
            const bool owner_exited=owner_ && WaitForSingleObject(owner_,0)==WAIT_OBJECT_0;
            if (released || owner_exited) CloseHandle(mutex_);
            mutex_=0;
        }
        if (owner_) { CloseHandle(owner_); owner_=0; }
    }
private:
    HANDLE mutex_, owner_;
    ConfigurationMutex(const ConfigurationMutex&);
    ConfigurationMutex& operator=(const ConfigurationMutex&);
};

typedef NTSTATUS (NTAPI *NtQueryInformationFileFn)(HANDLE,PIO_STATUS_BLOCK,PVOID,ULONG,FILE_INFORMATION_CLASS);
struct CheckedStreamInfo {
    ULONG next, name_bytes;
    LARGE_INTEGER size, allocated;
    WCHAR name[1];
};
bool HasOnlyDefaultStream(HANDLE h) {
    const NtQueryInformationFileFn query=reinterpret_cast<NtQueryInformationFileFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationFile"));
    if (!query) return false;
    union { unsigned char bytes[4096]; ULONGLONG alignment; } buffer={};
    IO_STATUS_BLOCK io={};
    const NTSTATUS result=query(h,&io,buffer.bytes,sizeof(buffer.bytes),static_cast<FILE_INFORMATION_CLASS>(22));
    constexpr size_t header_bytes=offsetof(CheckedStreamInfo,name);
    if (result<0 || io.Information<header_bytes || io.Information>sizeof(buffer.bytes)) return false;
    CheckedStreamInfo info={};
    memcpy(&info,buffer.bytes,header_bytes);
    static const WCHAR only[]=L"::$DATA";
    return info.next==0u && info.name_bytes==(sizeof(only)-sizeof(WCHAR)) &&
           info.name_bytes<=io.Information-header_bytes &&
           memcmp(buffer.bytes+header_bytes,only,info.name_bytes)==0;
}

#ifdef LSS_CONFIG_VERIFICATION
// Verification builds provide this function; release builds contain no seam.
// 1=parents held, 2=original held, 3=original moved to backup,
// 4=planned file published, 5=planned file removed before rollback.
// Return 1 to inject a failure, 2 to retain artifacts as an interrupted step.
unsigned VerifyPoint(unsigned point) { return ::LssConfigVerifyPoint(point); }
#else
unsigned VerifyPoint(unsigned) { return 0u; }
#endif
PathState Inspect(HANDLE parent, const char* path) {
    wchar_t leaf[kSettingsPathMax+32];
    if (!WideLeaf(path,leaf,kSettingsPathMax+32)) return PATH_UNSAFE;
    OwnedHandle file;
    const NTSTATUS status=OpenRelative(parent,leaf,FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,FILE_OPEN,0,&file.value);
    if (status<0) {
        return status==static_cast<NTSTATUS>(0xC0000034u) || status==static_cast<NTSTATUS>(0xC000003Au)
            ? PATH_ABSENT : PATH_ERROR;
    }
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(file.value,&info)) return PATH_ERROR;
    if ((info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
        return PATH_UNSAFE;
    return PATH_FILE;
}
bool MakeAux(const char* path, const char* suffix, char* out, unsigned cap) {
    const int n=snprintf(out,cap,"%s%s",path,suffix);
    return n>0 && static_cast<unsigned>(n)<cap;
}
bool ReadHeld(HANDLE h, unsigned char* bytes, unsigned* size) {
    LARGE_INTEGER zero; zero.QuadPart=0;
    return h!=INVALID_HANDLE_VALUE && GetFileType(h)==FILE_TYPE_DISK &&
           SetFilePointerEx(h,zero,0,FILE_BEGIN) && ReadBoundedHandle(h,bytes,kSettingsReadMax,size,true);
}
bool ReadHashFile(HANDLE parent, const char* path, unsigned char* bytes, unsigned* size,
                  char content_hash[65], SettingsFileId* id) {
    wchar_t wide[kSettingsPathMax+32];
    if (!WideLeaf(path,wide,kSettingsPathMax+32)) return false;
    OwnedHandle file;
    if (OpenRelative(parent,wide,GENERIC_READ,FILE_SHARE_READ,FILE_OPEN,FILE_NON_DIRECTORY_FILE,&file.value)<0)
        return false;
    SettingsFileId found={};
    if (!FileId(file.value,false,&found) || !HasOnlyDefaultStream(file.value) ||
        !ReadHeld(file.value,bytes,size) || !lss::ui::Sha256HexOf(bytes,*size,content_hash)) return false;
    if (id) *id=found;
    return true;
}
bool EqualHeld(HANDLE h, const unsigned char* wanted, unsigned size, unsigned char* check) {
    unsigned got=0u;
    return ReadHeld(h,check,&got) && got==size && (!size || memcmp(wanted,check,size)==0);
}
bool CreateFresh(HANDLE parent, const char* path, const unsigned char* bytes, unsigned size, OwnedHandle* owned) {
    if (!owned || owned->value!=INVALID_HANDLE_VALUE) return false;
    wchar_t wide[kSettingsPathMax+32];
    if (!WideLeaf(path,wide,kSettingsPathMax+32)) return false;
    HANDLE h=INVALID_HANDLE_VALUE;
    if (OpenRelative(parent,wide,GENERIC_READ|GENERIC_WRITE|DELETE,0,FILE_CREATE,
                     FILE_NON_DIRECTORY_FILE|FILE_WRITE_THROUGH,&h)<0) return false;
    owned->value=h;
    DWORD wrote=0;
    return (!size || (WriteFile(h,bytes,size,&wrote,0) && wrote==size)) && FlushFileBuffers(h);
}
bool RemoveOwned(OwnedHandle* owned) {
    if (!owned || owned->value==INVALID_HANDLE_VALUE) return true;
    FILE_DISPOSITION_INFO disposition; disposition.DeleteFile=TRUE;
    if (!SetFileInformationByHandle(owned->value,FileDispositionInfo,&disposition,sizeof(disposition))) return false;
    owned->Close(); return true;
}
bool RemoveStaged(OwnedHandle* owned) {
    return owned && (owned->value==INVALID_HANDLE_VALUE || !VerifyPoint(17u)) && RemoveOwned(owned);
}
bool RenameOwned(HANDLE file, const char* to) {
    wchar_t wide[kSettingsPathMax+32];
    if (file==INVALID_HANDLE_VALUE || !Wide(to,wide,kSettingsPathMax+32)) return false;
    const unsigned length=static_cast<unsigned>(wcslen(wide));
    struct RenamePayload { FILE_RENAME_INFO info; wchar_t extra[kSettingsPathMax+32]; } payload={};
    payload.info.ReplaceIfExists=FALSE; payload.info.RootDirectory=0;
    payload.info.FileNameLength=length*sizeof(wchar_t);
    const size_t offset=offsetof(FILE_RENAME_INFO,FileName);
    memcpy(reinterpret_cast<unsigned char*>(&payload)+offset,wide,(length+1u)*sizeof(wchar_t));
    return SetFileInformationByHandle(file,FileRenameInfo,&payload,
        static_cast<DWORD>(offset+(length+1u)*sizeof(wchar_t)))!=0;
}

bool UpperHash(const char hash[65]) {
    if (!hash || hash[64]) return false;
    for (unsigned i=0u;i<64u;++i)
        if (!((hash[i]>='0' && hash[i]<='9') || (hash[i]>='A' && hash[i]<='F'))) return false;
    return true;
}
bool ValidObservation(const SettingsObservation& value) {
    if (!KnownId(value.parent)) return false;
    if (value.presence==SETTINGS_ABSENT) {
        if (!ZeroId(value.file) || value.byte_count) return false;
        for (unsigned i=0u;i<sizeof(value.sha256);++i) if (value.sha256[i]) return false;
        return true;
    }
    return value.presence==SETTINGS_PRESENT && KnownId(value.file) &&
           value.byte_count<=kSettingsReadMax && UpperHash(value.sha256);
}
bool SameObservation(const SettingsObservation& a, const SettingsObservation& b) {
    return ValidObservation(a) && ValidObservation(b) && a.presence==b.presence &&
           SameId(a.parent,b.parent) && SameId(a.file,b.file) && a.byte_count==b.byte_count &&
           (a.presence==SETTINGS_ABSENT || strcmp(a.sha256,b.sha256)==0);
}
bool SamePrepared(const SettingsPreparedCommit& a, const SettingsPreparedCommit& b) {
    if (!a.token || a.token!=b.token || a.revision!=b.revision ||
        !SameObservation(a.expected_before,b.expected_before) || a.output_bytes!=b.output_bytes ||
        !UpperHash(a.output_sha256) || !UpperHash(b.output_sha256) ||
        strcmp(a.output_sha256,b.output_sha256)) return false;
    return true;
}
bool HeldObservation(HANDLE file, const SettingsFileId& parent, unsigned char* bytes,
                     SettingsObservation* observation) {
    if (!observation) return false;
    SettingsObservation value={}; value.presence=SETTINGS_PRESENT; value.parent=parent;
    if (!FileId(file,false,&value.file) || !HasOnlyDefaultStream(file) ||
        !ReadHeld(file,bytes,&value.byte_count) ||
        !lss::ui::Sha256HexOf(bytes,value.byte_count,value.sha256)) return false;
    *observation=value; return true;
}
bool WriteHeld(HANDLE file, const unsigned char* bytes, unsigned size, bool append) {
    LARGE_INTEGER where; where.QuadPart=0;
    if (!SetFilePointerEx(file,where,0,append ? FILE_END : FILE_BEGIN) ||
        (!append && !SetEndOfFile(file))) return false;
    DWORD written=0;
    return (!size || (WriteFile(file,bytes,size,&written,0) && written==size)) && FlushFileBuffers(file);
}
bool OpenOptional(HANDLE parent, const char* path, OwnedHandle* file, bool* present) {
    if (!file || !present || file->value!=INVALID_HANDLE_VALUE) return false;
    wchar_t leaf[kSettingsPathMax+32]; if (!WideLeaf(path,leaf,kSettingsPathMax+32)) return false;
    const NTSTATUS result=OpenRelative(parent,leaf,GENERIC_READ|GENERIC_WRITE|DELETE,0,FILE_OPEN,
                                       FILE_NON_DIRECTORY_FILE|FILE_WRITE_THROUGH,&file->value);
    if (result<0) {
        if (result==static_cast<NTSTATUS>(0xC0000034u) || result==static_cast<NTSTATUS>(0xC000003Au)) {
            *present=false; return true;
        }
        return false;
    }
    *present=true; return true;
}
bool NameMatchesHeld(HANDLE parent, const char* path, HANDLE held, const SettingsFileId& expected) {
    wchar_t leaf[kSettingsPathMax+32];
    if (!WideLeaf(path,leaf,kSettingsPathMax+32) || !KnownId(expected)) return false;
    OwnedHandle named;
    if (OpenRelative(parent,leaf,FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                     FILE_OPEN,FILE_NON_DIRECTORY_FILE,&named.value)<0) return false;
    SettingsFileId at_name={}, held_id={};
    return FileId(named.value,false,&at_name) && FileId(held,false,&held_id) &&
           SameId(at_name,expected) && SameId(held_id,expected);
}

// Removal observes raw bytes, including files that cannot be parsed as the
// current schema. Stream the hash so a larger future INI need not be loaded.
bool HeldRemovalObservation(HANDLE file, const SettingsFileId& parent, SettingsObservation* out) {
    SettingsObservation value={}; value.presence=SETTINGS_PRESENT; value.parent=parent;
    LARGE_INTEGER length={}, zero={};
    if (!out || !FileId(file,false,&value.file) || !HasOnlyDefaultStream(file) ||
        !GetFileSizeEx(file,&length) || length.QuadPart<0 || length.QuadPart>0xFFFFFFFFLL ||
        !SetFilePointerEx(file,zero,0,FILE_BEGIN)) return false;
    HCRYPTPROV provider=0; HCRYPTHASH hash=0;
    if (!CryptAcquireContextA(&provider,0,0,PROV_RSA_AES,CRYPT_VERIFYCONTEXT)) return false;
    bool ok=CryptCreateHash(provider,CALG_SHA_256,0,0,&hash)!=0;
    BYTE buffer[16384]; DWORD got=0; unsigned long long total=0;
    while (ok) {
        if (!ReadFile(file,buffer,sizeof(buffer),&got,0)) { ok=false; break; }
        if (!got) break;
        total+=got;
        if (total>static_cast<unsigned long long>(length.QuadPart) ||
            !CryptHashData(hash,buffer,got,0)) ok=false;
    }
    BYTE digest[32]; DWORD digest_size=sizeof(digest);
    if (ok) ok=total==static_cast<unsigned long long>(length.QuadPart) &&
        CryptGetHashParam(hash,HP_HASHVAL,digest,&digest_size,0)!=0 && digest_size==sizeof(digest);
    if (ok) {
        static const char hex[]="0123456789ABCDEF";
        for (unsigned i=0u;i<sizeof(digest);++i) {
            value.sha256[i*2u]=hex[digest[i]>>4u];
            value.sha256[i*2u+1u]=hex[digest[i]&15u];
        }
        value.byte_count=static_cast<unsigned>(length.QuadPart);
        *out=value;
    }
    if (hash) CryptDestroyHash(hash);
    CryptReleaseContext(provider,0);
    return ok;
}

bool ValidRemovalObservation(const SettingsObservation& value) {
    if (value.presence==SETTINGS_PRESENT)
        return KnownId(value.parent) && KnownId(value.file) && UpperHash(value.sha256);
    if (value.presence!=SETTINGS_ABSENT || (!KnownId(value.parent) && !ZeroId(value.parent)) ||
        !ZeroId(value.file) || value.byte_count) return false;
    for (unsigned i=0u;i<sizeof(value.sha256);++i) if (value.sha256[i]) return false;
    return true;
}
bool SameRemovalObservation(const SettingsObservation& left, const SettingsObservation& right) {
    if (!ValidRemovalObservation(left) || !ValidRemovalObservation(right) ||
        left.presence!=right.presence || !SameId(left.parent,right.parent)) return false;
    return left.presence==SETTINGS_ABSENT ||
        (SameId(left.file,right.file) && left.byte_count==right.byte_count &&
         strcmp(left.sha256,right.sha256)==0);
}

SettingsStatus CheckRemovalAuxiliaries(HANDLE parent, const char* path) {
    const char* const suffixes[]={".lss-journal",".lss-tmp",".lss-backup",".lss-import"};
    for (unsigned i=0u;i<sizeof(suffixes)/sizeof(suffixes[0]);++i) {
        char auxiliary[kSettingsPathMax+32];
        if (!MakeAux(path,suffixes[i],auxiliary,sizeof(auxiliary))) return CONFIG_UNSAFE_PATH;
        if (Inspect(parent,auxiliary)!=PATH_ABSENT) return CONFIG_RECOVERY_REQUIRED;
    }
    return CONFIG_OK;
}

// The returned handle remains exclusive until the caller has compared the
// observation and, for deletion, marked that same object for disposition.
SettingsStatus OpenRemovalTarget(HANDLE parent, const char* path, bool deleting,
                                 OwnedHandle* file, SettingsObservation* observed) {
    const SettingsStatus auxiliaries=CheckRemovalAuxiliaries(parent,path);
    if (auxiliaries!=CONFIG_OK) return auxiliaries;
    SettingsObservation value={}; value.presence=SETTINGS_ABSENT;
    if (!file || !observed || file->value!=INVALID_HANDLE_VALUE ||
        !FileId(parent,true,&value.parent)) return CONFIG_UNSAFE_PATH;
    wchar_t leaf[kSettingsPathMax+32];
    if (!WideLeaf(path,leaf,kSettingsPathMax+32)) return CONFIG_UNSAFE_PATH;
    const ACCESS_MASK access=GENERIC_READ | (deleting ? DELETE : 0u);
    const NTSTATUS result=OpenRelative(parent,leaf,access,0,FILE_OPEN,FILE_NON_DIRECTORY_FILE,&file->value);
    if (result<0) {
        if (result!=static_cast<NTSTATUS>(0xC0000034u) &&
            result!=static_cast<NTSTATUS>(0xC000003Au)) return CONFIG_UNREADABLE;
        *observed=value; return CONFIG_ABSENT;
    }
    if (!HeldRemovalObservation(file->value,value.parent,&value)) return CONFIG_UNREADABLE;
    *observed=value; return CONFIG_OK;
}

enum { kConfigJournalMax=2048 };
struct ConfigJournal {
    SettingsFileId journal, parent, old_file, staged_file;
    bool old_present, has_staged;
    unsigned old_bytes, planned_bytes;
    char old_hash[65], planned_hash[65];
};
bool JournalLine(const unsigned char** cursor, const unsigned char* end, const char* prefix,
                 char* value, unsigned capacity) {
    const size_t prefix_size=strlen(prefix);
    if (!cursor || !*cursor || !value || !capacity ||
        static_cast<size_t>(end-*cursor)<prefix_size || memcmp(*cursor,prefix,prefix_size)) return false;
    const unsigned char* begin=*cursor+prefix_size;
    const unsigned char* newline=static_cast<const unsigned char*>(memchr(begin,'\n',end-begin));
    if (!newline || static_cast<size_t>(newline-begin)>=capacity || memchr(begin,0,newline-begin)) return false;
    memcpy(value,begin,newline-begin); value[newline-begin]=0; *cursor=newline+1u; return true;
}
bool ParseHexWord(const char* text, unsigned* result) {
    unsigned value=0u;
    for (unsigned i=0u;i<8u;++i) {
        const char c=text[i];
        if (!((c>='0' && c<='9') || (c>='A' && c<='F'))) return false;
        value=(value<<4u)|static_cast<unsigned>(c<='9' ? c-'0' : c-'A'+10);
    }
    *result=value; return true;
}
bool ParseId(const char* text, SettingsFileId* id) {
    return text && id && strlen(text)==26u && text[8]==':' && text[17]==':' &&
           ParseHexWord(text,&id->volume) && ParseHexWord(text+9,&id->file_high) &&
           ParseHexWord(text+18,&id->file_low);
}
bool ParseCount(const char* text, unsigned* value) {
    if (!text || !*text || !value || (text[0]=='0' && text[1])) return false;
    unsigned n=0u;
    for (const char* p=text;*p;++p) {
        if (*p<'0' || *p>'9' || n>(kSettingsReadMax-static_cast<unsigned>(*p-'0'))/10u) return false;
        n=n*10u+static_cast<unsigned>(*p-'0');
    }
    *value=n; return true;
}
bool JournalHeader(const SettingsFileId& journal, const SettingsObservation& before,
                   unsigned output_size, const char output_hash[65],
                   unsigned char* bytes, unsigned* size) {
    if (!bytes || !size || !KnownId(journal) || !ValidObservation(before) ||
        !UpperHash(output_hash) || output_size>kSettingsReadMax) return false;
    const int first=snprintf(reinterpret_cast<char*>(bytes),kConfigJournalMax,
        "LSS-CONFIG-2\njournal_id=%08lX:%08lX:%08lX\nparent_id=%08lX:%08lX:%08lX\n"
        "old=%s\nold_id=%08lX:%08lX:%08lX\nold_bytes=%u\nold_sha256=%s\n"
        "planned_sha256=%s\nplanned_bytes=%u\n",
        static_cast<unsigned long>(journal.volume),static_cast<unsigned long>(journal.file_high),
        static_cast<unsigned long>(journal.file_low),static_cast<unsigned long>(before.parent.volume),
        static_cast<unsigned long>(before.parent.file_high),static_cast<unsigned long>(before.parent.file_low),
        before.presence==SETTINGS_PRESENT ? "present" : "absent",
        static_cast<unsigned long>(before.file.volume),static_cast<unsigned long>(before.file.file_high),
        static_cast<unsigned long>(before.file.file_low),before.byte_count,
        before.presence==SETTINGS_PRESENT ? before.sha256 : "-",output_hash,output_size);
    if (first<=0 || static_cast<unsigned>(first)>=kConfigJournalMax) return false;
    char hash[65]; if (!lss::ui::Sha256HexOf(bytes,static_cast<unsigned>(first),hash)) return false;
    const int second=snprintf(reinterpret_cast<char*>(bytes)+first,kConfigJournalMax-first,
                              "header_sha256=%s\n",hash);
    if (second<=0 || static_cast<unsigned>(second)>=kConfigJournalMax-static_cast<unsigned>(first)) return false;
    *size=static_cast<unsigned>(first+second); return true;
}
bool JournalAddStage(unsigned char* bytes, unsigned* size, const SettingsFileId& staged) {
    if (!bytes || !size || *size>=kConfigJournalMax || !KnownId(staged)) return false;
    const int n=snprintf(reinterpret_cast<char*>(bytes)+*size,kConfigJournalMax-*size,
        "staged_id=%08lX:%08lX:%08lX\n",static_cast<unsigned long>(staged.volume),
        static_cast<unsigned long>(staged.file_high),static_cast<unsigned long>(staged.file_low));
    if (n<=0 || static_cast<unsigned>(n)>=kConfigJournalMax-*size) return false;
    *size+=static_cast<unsigned>(n);
    char hash[65]; if (!lss::ui::Sha256HexOf(bytes,*size,hash)) return false;
    const int suffix=snprintf(reinterpret_cast<char*>(bytes)+*size,kConfigJournalMax-*size,
                              "record_sha256=%s\n",hash);
    if (suffix<=0 || static_cast<unsigned>(suffix)>=kConfigJournalMax-*size) return false;
    *size+=static_cast<unsigned>(suffix); return true;
}
bool ParseJournal(const unsigned char* bytes, unsigned size, ConfigJournal* output) {
    static const char magic[]="LSS-CONFIG-2\n";
    if (!bytes || !output || size>kConfigJournalMax || size<sizeof(magic)-1u ||
        memcmp(bytes,magic,sizeof(magic)-1u)) return false;
    ConfigJournal value={};
    const unsigned char* p=bytes+sizeof(magic)-1u; const unsigned char* end=bytes+size;
    char field[80]={};
    if (!JournalLine(&p,end,"journal_id=",field,sizeof(field)) || !ParseId(field,&value.journal) ||
        !JournalLine(&p,end,"parent_id=",field,sizeof(field)) || !ParseId(field,&value.parent) ||
        !JournalLine(&p,end,"old=",field,sizeof(field))) return false;
    if (!strcmp(field,"present")) value.old_present=true;
    else if (strcmp(field,"absent")) return false;
    if (!JournalLine(&p,end,"old_id=",field,sizeof(field)) || !ParseId(field,&value.old_file) ||
        !JournalLine(&p,end,"old_bytes=",field,sizeof(field)) || !ParseCount(field,&value.old_bytes) ||
        !JournalLine(&p,end,"old_sha256=",field,sizeof(field))) return false;
    if (value.old_present) { if (!UpperHash(field)) return false; memcpy(value.old_hash,field,65u); }
    else if (strcmp(field,"-") || !ZeroId(value.old_file) || value.old_bytes) return false;
    if (!JournalLine(&p,end,"planned_sha256=",field,sizeof(field)) || !UpperHash(field)) return false;
    memcpy(value.planned_hash,field,65u);
    if (!JournalLine(&p,end,"planned_bytes=",field,sizeof(field)) || !ParseCount(field,&value.planned_bytes))
        return false;
    const unsigned char* header_end=p;
    char hash[65];
    if (!JournalLine(&p,end,"header_sha256=",field,sizeof(field)) || !UpperHash(field) ||
        !lss::ui::Sha256HexOf(bytes,static_cast<unsigned>(header_end-bytes),hash) || strcmp(field,hash)) return false;
    if (!KnownId(value.journal) || !KnownId(value.parent) ||
        (value.old_present && !KnownId(value.old_file))) return false;
    if (p==end) { *output=value; return true; }
    if (!JournalLine(&p,end,"staged_id=",field,sizeof(field)) || !ParseId(field,&value.staged_file) ||
        !KnownId(value.staged_file)) return false;
    const unsigned char* record_end=p;
    if (!JournalLine(&p,end,"record_sha256=",field,sizeof(field)) || !UpperHash(field) || p!=end ||
        !lss::ui::Sha256HexOf(bytes,static_cast<unsigned>(record_end-bytes),hash) || strcmp(field,hash)) return false;
    value.has_staged=true; *output=value; return true;
}
} // namespace

struct ConfigurationPlanState {
    SettingsPreparedCommit prepared;
    SettingsStagedCommit staged;
    LastStandSettings accepted;
    LastStandSettingsOrigins accepted_origins;
    unsigned char bytes[kSettingsReadMax];
    DirectoryCustody parents;
    ConfigurationMutex mutex;
    OwnedHandle original, journal, temporary;
    char journal_path[kSettingsPathMax+32], temp_path[kSettingsPathMax+32], backup_path[kSettingsPathMax+32];
    unsigned phase; // 0 prepared, 1 staged, 2 published
    bool original_moved, published, compatibility_commit;
    ConfigurationPlanState() : prepared(), staged(), accepted(), accepted_origins(), phase(0u),
                               original_moved(false), published(false), compatibility_commit(false) {
        journal_path[0]=temp_path[0]=backup_path[0]=0;
    }
};
namespace {
void FreePlan(ConfigurationPlanState* state) {
    if (state) { state->~ConfigurationPlanState(); HeapFree(GetProcessHeap(),0,state); }
}
} // namespace

ConfigurationService::ConfigurationService(const char* ini_path, const NativeSettingsValidation* native)
    : native_(), snapshot_(DefaultLastStandSettings()), origins_(), revision_(0u), status_(CONFIG_UNSAFE_PATH),
      loaded_absent_(false), origins_available_(false), loaded_observation_(),
      loaded_observation_available_(false), next_plan_token_(0u), plan_(0) {
    path_[0]=0; loaded_hash_[0]=0;
    if (native) native_=*native;
    if (ini_path && strlen(ini_path)<sizeof(path_)) {
        memcpy(path_,ini_path,strlen(ini_path)+1u);
        if (SafePath(path_,"LSS.ini")) status_=CONFIG_ABSENT;
    }
}

ConfigurationService::~ConfigurationService() { DiscardPlan(); }
void ConfigurationService::DiscardPlan() { FreePlan(plan_); plan_=0; }

SettingsStatus ConfigurationService::Load(SettingsReport* report) {
    if (plan_ && plan_->phase) return CONFIG_CONFLICT;
    DiscardPlan();
    if (report) *report=SettingsReport();
    snapshot_=DefaultLastStandSettings(); loaded_hash_[0]=0; loaded_absent_=false;
    origins_available_=false; loaded_observation_available_=false;
    ++revision_;
    DirectoryCustody parents; if (!parents.Acquire(path_,"LSS.ini")) return status_=CONFIG_UNSAFE_PATH;
    ConfigurationMutex mutex;
    if (!mutex.Acquire(parents.MutexRoot(path_))) return status_=CONFIG_CONFLICT;
    SettingsFileId parent_id={}; if (!FileId(parents.Parent(),true,&parent_id)) return status_=CONFIG_UNSAFE_PATH;
    char journal[kSettingsPathMax+32], temp[kSettingsPathMax+32], backup[kSettingsPathMax+32];
    if (!MakeAux(path_,".lss-journal",journal,sizeof(journal)) ||
        !MakeAux(path_,".lss-tmp",temp,sizeof(temp)) ||
        !MakeAux(path_,".lss-backup",backup,sizeof(backup))) return status_=CONFIG_UNSAFE_PATH;
    if (Inspect(parents.Parent(),journal)!=PATH_ABSENT || Inspect(parents.Parent(),temp)!=PATH_ABSENT ||
        Inspect(parents.Parent(),backup)!=PATH_ABSENT)
        return status_=CONFIG_RECOVERY_REQUIRED;
    const PathState state=Inspect(parents.Parent(),path_);
    if (state==PATH_ABSENT) {
        loaded_absent_=true; loaded_observation_=SettingsObservation();
        loaded_observation_.presence=SETTINGS_ABSENT; loaded_observation_.parent=parent_id;
        loaded_observation_available_=true; return status_=CONFIG_ABSENT;
    }
    if (state==PATH_UNSAFE) return status_=CONFIG_UNSAFE_PATH;
    if (state!=PATH_FILE) return status_=CONFIG_UNREADABLE;
    Buffers memory(1u); if (!memory.data) return status_=CONFIG_IO_FAILED;
    unsigned char* bytes=memory.at(0u); unsigned size=0u;
    SettingsFileId file_id={};
    if (!ReadHashFile(parents.Parent(),path_,bytes,&size,loaded_hash_,&file_id)) return status_=CONFIG_UNREADABLE;
    LastStandSettings parsed=DefaultLastStandSettings();
    LastStandSettingsOrigins parsed_origins={};
    const SettingsStatus parsed_status=settings_detail::ReadV1WithOrigins(bytes,size,&native_,&parsed,
                                                                           &parsed_origins,report);
    if (parsed_status!=CONFIG_OK) return status_=parsed_status;
    snapshot_=parsed; origins_=parsed_origins; origins_available_=true;
    loaded_observation_=SettingsObservation(); loaded_observation_.presence=SETTINGS_PRESENT;
    loaded_observation_.parent=parent_id; loaded_observation_.file=file_id;
    loaded_observation_.byte_count=size; memcpy(loaded_observation_.sha256,loaded_hash_,65u);
    loaded_observation_available_=true; return status_=CONFIG_OK;
}

SettingsStatus ConfigurationService::ObserveForRemoval(SettingsObservation* observed) {
    if (!observed || plan_) return CONFIG_CONFLICT;
    DirectoryCustody parents; bool missing_parent=false;
    if (!parents.Acquire(path_,"LSS.ini",&missing_parent)) {
        if (!missing_parent) return CONFIG_UNSAFE_PATH;
        SettingsObservation absent={}; absent.presence=SETTINGS_ABSENT;
        *observed=absent; return CONFIG_ABSENT;
    }
    ConfigurationMutex mutex;
    if (!mutex.Acquire(parents.MutexRoot(path_))) return CONFIG_CONFLICT;
    OwnedHandle file; SettingsObservation value={};
    const SettingsStatus result=OpenRemovalTarget(parents.Parent(),path_,false,&file,&value);
    if (result==CONFIG_OK || result==CONFIG_ABSENT) *observed=value;
    return result;
}

void ConfigurationService::ForgetRemovedSettings() {
    snapshot_=DefaultLastStandSettings();
    loaded_hash_[0]=0; loaded_absent_=false;
    origins_available_=false; loaded_observation_available_=false;
    ++revision_; status_=CONFIG_ABSENT;
}

SettingsStatus ConfigurationService::RemoveSettings(const SettingsObservation& expected) {
    if (plan_ || !ValidRemovalObservation(expected)) return CONFIG_CONFLICT;
    DirectoryCustody parents; bool missing_parent=false;
    if (!parents.Acquire(path_,"LSS.ini",&missing_parent)) {
        if (!missing_parent) return CONFIG_UNSAFE_PATH;
        SettingsObservation absent={}; absent.presence=SETTINGS_ABSENT;
        if (!SameRemovalObservation(expected,absent)) return CONFIG_CONFLICT;
        ForgetRemovedSettings(); return CONFIG_ABSENT;
    }
    ConfigurationMutex mutex;
    if (!mutex.Acquire(parents.MutexRoot(path_))) return CONFIG_CONFLICT;
    OwnedHandle file; SettingsObservation actual={};
    const SettingsStatus result=OpenRemovalTarget(parents.Parent(),path_,true,&file,&actual);
    if (result!=CONFIG_OK && result!=CONFIG_ABSENT) return result;
    if (!SameRemovalObservation(expected,actual)) return CONFIG_CONFLICT;
    if (result==CONFIG_ABSENT) { ForgetRemovedSettings(); return CONFIG_ABSENT; }
    if (!RemoveOwned(&file)) return CONFIG_IO_FAILED;
    const bool absent=Inspect(parents.Parent(),path_)==PATH_ABSENT;
    ForgetRemovedSettings();
    if (!absent) { status_=CONFIG_RECOVERY_REQUIRED; return CONFIG_RECOVERY_REQUIRED; }
    return CONFIG_OK;
}

bool ConfigurationService::CopyLoadedObservation(SettingsObservation* out) const {
    if (!out || !loaded_observation_available_ || (status_!=CONFIG_OK && status_!=CONFIG_ABSENT) ||
        (plan_ && plan_->phase)) return false;
    *out=loaded_observation_; return true;
}

bool ConfigurationService::CopySnapshotWithOrigins(LastStandSettings* settings,
                                                    LastStandSettingsOrigins* origins,
                                                    unsigned* revision) const {
    if (!settings || !origins || !revision || status_!=CONFIG_OK || !origins_available_) return false;
    *settings=snapshot_; *origins=origins_; *revision=revision_; return true;
}
SettingsStatus ConfigurationService::RevalidatePending(const NativeSettingsValidation* native,
                                                        SettingsReport* report) {
    if (plan_ && plan_->phase) return CONFIG_CONFLICT;
    DiscardPlan();
    // A fresh destination has no pending snapshot yet, but the game adapter
    // must be able to install its validator before the first custom commit.
    // No file, snapshot or revision is changed in this state.
    if (status_==CONFIG_ABSENT && loaded_absent_) {
        native_=native ? *native : NativeSettingsValidation();
        if (report) *report=SettingsReport();
        return CONFIG_OK;
    }
    if (status_!=CONFIG_OK) return CONFIG_CONFLICT;
    native_=native ? *native : NativeSettingsValidation();
    LastStandSettings refreshed=snapshot_;
    LastStandSettingsOrigins refreshed_origins=origins_;
    if (settings_detail::RefreshPendingWithOrigins(&refreshed,&refreshed_origins,&native_,report)) {
        snapshot_=refreshed; origins_=refreshed_origins; ++revision_;
    }
    return CONFIG_OK;
}

SettingsStatus ConfigurationService::PrepareCommitInternal(const LastStandSettings& candidate,
    unsigned expected_revision, const SettingsObservation& expected_before, SettingsPreparedCommit* prepared,
    SettingsReport* report, bool compatibility) {
    if (plan_ && plan_->phase) return CONFIG_CONFLICT;
    DiscardPlan();
    if (!prepared || expected_revision!=revision_ || !loaded_observation_available_ ||
        (status_!=CONFIG_OK && status_!=CONFIG_ABSENT) || !ValidObservation(expected_before)) return CONFIG_CONFLICT;
    if (compatibility) {
        if (expected_before.presence!=loaded_observation_.presence ||
            (expected_before.presence==SETTINGS_PRESENT && strcmp(expected_before.sha256,loaded_hash_)))
            return CONFIG_CONFLICT;
    } else if (!SameObservation(expected_before,loaded_observation_)) return CONFIG_CONFLICT;
    if (next_plan_token_==0xFFFFFFFFu) return CONFIG_IO_FAILED;
    void* allocation=HeapAlloc(GetProcessHeap(),0,sizeof(ConfigurationPlanState));
    if (!allocation) return CONFIG_IO_FAILED;
    ConfigurationPlanState* state=new (allocation) ConfigurationPlanState();
    state->compatibility_commit=compatibility;
    state->accepted=candidate;
    const SettingsStatus validation=settings_detail::ValidateUpdateWithOrigins(&state->accepted,
        &state->accepted_origins,status_==CONFIG_OK ? &snapshot_ : 0,
        origins_available_ ? &origins_ : 0,&native_,report);
    if (validation!=CONFIG_OK) { FreePlan(state); return validation; }
    unsigned size=0u;
    if (!settings_detail::WriteV1WithOrigins(state->accepted,&state->accepted_origins,
                                              state->bytes,kSettingsReadMax,&size)) {
        FreePlan(state); return CONFIG_INVALID_UPDATE;
    }
    state->prepared.revision=revision_; state->prepared.token=++next_plan_token_;
    state->prepared.expected_before=expected_before;
    state->prepared.output_bytes=size;
    if (!lss::ui::Sha256HexOf(state->bytes,size,state->prepared.output_sha256)) {
        FreePlan(state); return CONFIG_IO_FAILED;
    }
    plan_=state; *prepared=state->prepared; return CONFIG_OK;
}

SettingsStatus ConfigurationService::PrepareCommit(const LastStandSettings& candidate,
    unsigned expected_revision, const SettingsObservation& expected_before,
    SettingsPreparedCommit* prepared, SettingsReport* report) {
    return PrepareCommitInternal(candidate,expected_revision,expected_before,prepared,report,false);
}

namespace {
bool SameStaged(const SettingsStagedCommit& a, const SettingsStagedCommit& b) {
    return SamePrepared(a.prepared,b.prepared) && KnownId(a.staged_file) && SameId(a.staged_file,b.staged_file);
}
bool HeldMatches(HANDLE file, const SettingsObservation& expected, unsigned char* scratch) {
    SettingsObservation actual={};
    return expected.presence==SETTINGS_PRESENT && HeldObservation(file,expected.parent,scratch,&actual) &&
           SameObservation(actual,expected);
}
bool StagedMatches(HANDLE file, const SettingsStagedCommit& staged, unsigned char* scratch) {
    SettingsObservation actual={};
    return HeldObservation(file,staged.prepared.expected_before.parent,scratch,&actual) &&
           SameId(actual.file,staged.staged_file) && actual.byte_count==staged.prepared.output_bytes &&
           strcmp(actual.sha256,staged.prepared.output_sha256)==0;
}
bool ValidPlannedV1(HANDLE file, const SettingsStagedCommit& staged,
                    const unsigned char* expected, unsigned char* scratch) {
    if (!StagedMatches(file,staged,scratch) ||
        (staged.prepared.output_bytes && memcmp(scratch,expected,staged.prepared.output_bytes))) return false;
    LastStandSettings parsed=DefaultLastStandSettings(); LastStandSettingsOrigins origins={}; SettingsReport report={};
    if (settings_detail::ReadV1WithOrigins(scratch,staged.prepared.output_bytes,0,&parsed,&origins,&report)!=CONFIG_OK)
        return false;
    unsigned size=0u;
    return settings_detail::WriteV1WithOrigins(parsed,&origins,scratch,kSettingsReadMax,&size) &&
           size==staged.prepared.output_bytes && (!size || memcmp(scratch,expected,size)==0);
}
bool LiveJournalMatches(ConfigurationPlanState* state, unsigned char* scratch) {
    if (!state) return false;
    unsigned size=0u; ConfigJournal journal={}; SettingsFileId held_journal={}, held_parent={};
    const SettingsObservation& before=state->prepared.expected_before;
    return FileId(state->journal.value,false,&held_journal) && HasOnlyDefaultStream(state->journal.value) &&
           FileId(state->parents.Parent(),true,&held_parent) && SameId(held_parent,before.parent) &&
           ReadHeld(state->journal.value,scratch,&size) && ParseJournal(scratch,size,&journal) &&
           journal.has_staged && SameId(journal.journal,held_journal) && SameId(journal.parent,held_parent) &&
           journal.old_present==(before.presence==SETTINGS_PRESENT) && SameId(journal.old_file,before.file) &&
           journal.old_bytes==before.byte_count &&
           (!journal.old_present || strcmp(journal.old_hash,before.sha256)==0) &&
           journal.planned_bytes==state->prepared.output_bytes &&
           strcmp(journal.planned_hash,state->prepared.output_sha256)==0 &&
           SameId(journal.staged_file,state->staged.staged_file);
}
} // namespace

SettingsStatus ConfigurationService::StageCommit(const SettingsPreparedCommit& prepared,
                                                  SettingsStagedCommit* staged) {
    return StageCommitInternal(prepared,staged);
}

SettingsStatus ConfigurationService::StageCommitInternal(const SettingsPreparedCommit& prepared,
    SettingsStagedCommit* staged) {
    if (!plan_ || plan_->phase || !staged || !SamePrepared(prepared,plan_->prepared) ||
        revision_!=prepared.revision || (status_!=CONFIG_OK && status_!=CONFIG_ABSENT)) return CONFIG_CONFLICT;
    ConfigurationPlanState* state=plan_;
    const auto leave=[this](SettingsStatus result, bool clean) -> SettingsStatus {
        if (clean && plan_) {
            const bool temp_removed=RemoveStaged(&plan_->temporary);
            // Never retire the sole journal if removal of our staged object
            // failed, or if a temp/backup name no longer matches the cleanup.
            const bool names_clear=temp_removed &&
                (!plan_->temp_path[0] || Inspect(plan_->parents.Parent(),plan_->temp_path)==PATH_ABSENT) &&
                (!plan_->backup_path[0] || Inspect(plan_->parents.Parent(),plan_->backup_path)==PATH_ABSENT);
            const bool journal_removed=names_clear && RemoveOwned(&plan_->journal);
            if (!journal_removed ||
                (plan_->journal_path[0] && Inspect(plan_->parents.Parent(),plan_->journal_path)!=PATH_ABSENT))
                result=CONFIG_RECOVERY_REQUIRED;
        }
        if (result==CONFIG_RECOVERY_REQUIRED) { status_=result; loaded_observation_available_=false; }
        DiscardPlan(); return result;
    };
    if (!state->parents.Acquire(path_,"LSS.ini")) return leave(CONFIG_UNSAFE_PATH,false);
    if (!state->mutex.Acquire(state->parents.MutexRoot(path_))) return leave(CONFIG_CONFLICT,false);
    if (VerifyPoint(1u)) return leave(CONFIG_IO_FAILED,false);
    SettingsFileId parent={};
    if (!FileId(state->parents.Parent(),true,&parent) || !SameId(parent,prepared.expected_before.parent))
        return leave(CONFIG_CONFLICT,false);
    if (!MakeAux(path_,".lss-journal",state->journal_path,sizeof(state->journal_path)) ||
        !MakeAux(path_,".lss-tmp",state->temp_path,sizeof(state->temp_path)) ||
        !MakeAux(path_,".lss-backup",state->backup_path,sizeof(state->backup_path)))
        return leave(CONFIG_UNSAFE_PATH,false);
    if (Inspect(state->parents.Parent(),state->journal_path)!=PATH_ABSENT ||
        Inspect(state->parents.Parent(),state->temp_path)!=PATH_ABSENT ||
        Inspect(state->parents.Parent(),state->backup_path)!=PATH_ABSENT)
        return leave(CONFIG_RECOVERY_REQUIRED,false);
    Buffers scratch(1u); if (!scratch.data) return leave(CONFIG_IO_FAILED,false);
    if (prepared.expected_before.presence==SETTINGS_ABSENT) {
        if (Inspect(state->parents.Parent(),path_)!=PATH_ABSENT) return leave(CONFIG_CONFLICT,false);
    } else {
        bool present=false;
        if (!OpenOptional(state->parents.Parent(),path_,&state->original,&present) || !present ||
            !HeldMatches(state->original.value,prepared.expected_before,scratch.at(0u)))
            return leave(CONFIG_CONFLICT,false);
    }
    if (VerifyPoint(2u)) return leave(CONFIG_IO_FAILED,false);
    unsigned char journal_bytes[kConfigJournalMax]; unsigned journal_size=0u;
    if (!CreateFresh(state->parents.Parent(),state->journal_path,0,0u,&state->journal))
        return leave(CONFIG_IO_FAILED,true);
    SettingsFileId journal_id={};
    if (!FileId(state->journal.value,false,&journal_id) || !HasOnlyDefaultStream(state->journal.value) ||
        SameId(journal_id,prepared.expected_before.file) ||
        !JournalHeader(journal_id,prepared.expected_before,prepared.output_bytes,prepared.output_sha256,
                       journal_bytes,&journal_size) ||
        !WriteHeld(state->journal.value,journal_bytes,journal_size,false) ||
        !EqualHeld(state->journal.value,journal_bytes,journal_size,scratch.at(0u)))
        return leave(CONFIG_IO_FAILED,true);
    const unsigned header_point=VerifyPoint(6u);
    if (header_point) return leave(header_point==2u ? CONFIG_RECOVERY_REQUIRED : CONFIG_IO_FAILED,
                                   header_point!=2u);
    if (!CreateFresh(state->parents.Parent(),state->temp_path,state->bytes,prepared.output_bytes,&state->temporary) ||
        !EqualHeld(state->temporary.value,state->bytes,prepared.output_bytes,scratch.at(0u)))
        return leave(CONFIG_IO_FAILED,true);
    SettingsFileId staged_id={};
    if (!FileId(state->temporary.value,false,&staged_id) || !HasOnlyDefaultStream(state->temporary.value) ||
        SameId(staged_id,journal_id) || SameId(staged_id,prepared.expected_before.file))
        return leave(CONFIG_IO_FAILED,true);
    const unsigned temp_point=VerifyPoint(7u);
    if (temp_point) return leave(temp_point==2u ? CONFIG_RECOVERY_REQUIRED : CONFIG_IO_FAILED,temp_point!=2u);
    const unsigned header_size=journal_size;
    if (!JournalAddStage(journal_bytes,&journal_size,staged_id) ||
        !WriteHeld(state->journal.value,journal_bytes+header_size,journal_size-header_size,true) ||
        !EqualHeld(state->journal.value,journal_bytes,journal_size,scratch.at(0u)))
        return leave(CONFIG_IO_FAILED,true);
    state->staged.prepared=state->prepared; state->staged.staged_file=staged_id; state->phase=1u;
    if (!LiveJournalMatches(state,scratch.at(0u))) return leave(CONFIG_RECOVERY_REQUIRED,false);
    const unsigned staged_point=VerifyPoint(8u);
    if (staged_point) {
        if (staged_point==2u) return leave(CONFIG_RECOVERY_REQUIRED,false);
        const SettingsStagedCommit copy=state->staged;
        const SettingsStatus aborted=AbortStaged(copy);
        return aborted==CONFIG_OK ? CONFIG_IO_FAILED : aborted;
    }
    *staged=state->staged; return CONFIG_OK;
}

SettingsStatus ConfigurationService::PublishStaged(const SettingsStagedCommit& staged) {
    if (!plan_ || plan_->phase!=1u || !plan_->mutex.IsOwner() ||
        !SameStaged(staged,plan_->staged) || revision_!=staged.prepared.revision) return CONFIG_CONFLICT;
    ConfigurationPlanState* state=plan_;
    if (VerifyPoint(18u)) return CONFIG_IO_FAILED;
    Buffers scratch(1u); if (!scratch.data) return CONFIG_IO_FAILED;
    if (!LiveJournalMatches(state,scratch.at(0u)) || !StagedMatches(state->temporary.value,staged,scratch.at(0u)) ||
        (staged.prepared.expected_before.presence==SETTINGS_PRESENT &&
         !HeldMatches(state->original.value,staged.prepared.expected_before,scratch.at(0u)))) {
        status_=CONFIG_RECOVERY_REQUIRED; loaded_observation_available_=false; DiscardPlan(); return status_;
    }
    if (staged.prepared.expected_before.presence==SETTINGS_PRESENT) {
        state->original_moved=RenameOwned(state->original.value,state->backup_path);
        if (!state->original_moved || !FlushFileBuffers(state->original.value)) {
            const SettingsStatus aborted=AbortStaged(staged);
            return aborted==CONFIG_OK ? CONFIG_IO_FAILED : aborted;
        }
        const unsigned point=VerifyPoint(3u);
        if (point==2u) { status_=CONFIG_RECOVERY_REQUIRED; loaded_observation_available_=false; DiscardPlan(); return status_; }
        if (point) {
            const SettingsStatus aborted=AbortStaged(staged);
            return aborted==CONFIG_OK ? CONFIG_IO_FAILED : aborted;
        }
    }
    state->published=RenameOwned(state->temporary.value,path_);
    if (!state->published || !FlushFileBuffers(state->temporary.value)) {
        const bool conflict=!state->published && staged.prepared.expected_before.presence==SETTINGS_ABSENT &&
                            Inspect(state->parents.Parent(),path_)!=PATH_ABSENT;
        const SettingsStatus aborted=AbortStagedInternal(staged,state->compatibility_commit && conflict);
        return aborted==CONFIG_OK ? (conflict ? CONFIG_CONFLICT : CONFIG_IO_FAILED) : aborted;
    }
    state->phase=2u;
    const unsigned point=VerifyPoint(4u);
    if (point==2u) { status_=CONFIG_RECOVERY_REQUIRED; loaded_observation_available_=false; DiscardPlan(); return status_; }
    if (point || !ValidPlannedV1(state->temporary.value,staged,state->bytes,scratch.at(0u))) {
        const SettingsStatus aborted=AbortStaged(staged);
        return aborted==CONFIG_OK ? CONFIG_IO_FAILED : aborted;
    }
    return CONFIG_OK;
}

SettingsStatus ConfigurationService::AbortStaged(const SettingsStagedCommit& staged) {
    return AbortStagedInternal(staged,false);
}

SettingsStatus ConfigurationService::AbortStagedInternal(const SettingsStagedCommit& staged,
                                                         bool allow_foreign_new_destination) {
    if (!plan_ || !plan_->phase || !plan_->mutex.IsOwner() || !SameStaged(staged,plan_->staged))
        return CONFIG_CONFLICT;
    ConfigurationPlanState* state=plan_;
    Buffers scratch(1u);
    bool ok=scratch.data && LiveJournalMatches(state,scratch.at(0u)) &&
        StagedMatches(state->temporary.value,staged,scratch.at(0u)) &&
        (staged.prepared.expected_before.presence==SETTINGS_ABSENT ||
         HeldMatches(state->original.value,staged.prepared.expected_before,scratch.at(0u)));
    // If a foreign file appeared in the existing-file gap, retain both the
    // staged object and old preimage instead of discarding either one.
    if (ok && state->original_moved && !state->published &&
        Inspect(state->parents.Parent(),path_)!=PATH_ABSENT) ok=false;
    if (ok && staged.prepared.expected_before.presence==SETTINGS_ABSENT && !state->published &&
        !allow_foreign_new_destination && Inspect(state->parents.Parent(),path_)!=PATH_ABSENT) ok=false;
    if (ok && !state->published && !state->original_moved &&
        staged.prepared.expected_before.presence==SETTINGS_PRESENT &&
        !NameMatchesHeld(state->parents.Parent(),path_,state->original.value,
                         staged.prepared.expected_before.file)) ok=false;
    if (ok && state->published &&
        !NameMatchesHeld(state->parents.Parent(),path_,state->temporary.value,staged.staged_file)) ok=false;
    if (ok) ok=RemoveStaged(&state->temporary);
    if (ok && state->published && VerifyPoint(5u)) ok=false;
    if (ok && state->original_moved)
        ok=RenameOwned(state->original.value,path_) && FlushFileBuffers(state->original.value) &&
           HeldMatches(state->original.value,staged.prepared.expected_before,scratch.at(0u));
    if (ok) ok=Inspect(state->parents.Parent(),state->temp_path)==PATH_ABSENT &&
               Inspect(state->parents.Parent(),state->backup_path)==PATH_ABSENT;
    if (ok) ok=RemoveOwned(&state->journal);
    if (!ok) { status_=CONFIG_RECOVERY_REQUIRED; loaded_observation_available_=false; }
    DiscardPlan(); return ok ? CONFIG_OK : CONFIG_RECOVERY_REQUIRED;
}

SettingsStatus ConfigurationService::FinishStaged(const SettingsStagedCommit& staged) {
    if (!plan_ || plan_->phase!=2u || !plan_->mutex.IsOwner() || !SameStaged(staged,plan_->staged) ||
        revision_!=staged.prepared.revision) return CONFIG_CONFLICT;
    ConfigurationPlanState* state=plan_;
    Buffers scratch(1u);
    bool ok=scratch.data && LiveJournalMatches(state,scratch.at(0u)) &&
        ValidPlannedV1(state->temporary.value,staged,state->bytes,scratch.at(0u)) &&
        (staged.prepared.expected_before.presence==SETTINGS_ABSENT ||
         HeldMatches(state->original.value,staged.prepared.expected_before,scratch.at(0u)));
    if (ok && state->original_moved) ok=RemoveOwned(&state->original);
    if (ok && VerifyPoint(9u)) ok=false;
    if (ok) ok=Inspect(state->parents.Parent(),state->backup_path)==PATH_ABSENT &&
               Inspect(state->parents.Parent(),state->temp_path)==PATH_ABSENT;
    if (ok) ok=RemoveOwned(&state->journal);
    if (!ok) { status_=CONFIG_RECOVERY_REQUIRED; loaded_observation_available_=false; DiscardPlan(); return status_; }
    snapshot_=state->accepted; origins_=state->accepted_origins; origins_available_=true;
    loaded_observation_=SettingsObservation(); loaded_observation_.presence=SETTINGS_PRESENT;
    loaded_observation_.parent=staged.prepared.expected_before.parent; loaded_observation_.file=staged.staged_file;
    loaded_observation_.byte_count=staged.prepared.output_bytes;
    memcpy(loaded_observation_.sha256,staged.prepared.output_sha256,65u);
    memcpy(loaded_hash_,staged.prepared.output_sha256,65u);
    loaded_observation_available_=true; loaded_absent_=false; ++revision_; status_=CONFIG_OK;
    DiscardPlan(); return CONFIG_OK;
}

SettingsStatus ConfigurationService::AbortFailedCommit(SettingsStatus failure) {
    if (!plan_) return failure;
    if (!plan_->phase) { DiscardPlan(); return failure; }
    const SettingsStagedCommit staged=plan_->staged;
    const SettingsStatus aborted=AbortStagedInternal(staged,false);
    if (aborted==CONFIG_OK) return failure;
    // A wrapper caller has no staged ticket to retry. Preserve every object
    // and release the wrapper's held handles/mutex even if cleanup refused.
    if (plan_) { status_=CONFIG_RECOVERY_REQUIRED; loaded_observation_available_=false; DiscardPlan(); }
    return CONFIG_RECOVERY_REQUIRED;
}

SettingsStatus ConfigurationService::Commit(const LastStandSettings& candidate, unsigned expected_revision,
                                              SettingsReport* report) {
    if ((plan_ && plan_->phase) || expected_revision!=revision_ || !loaded_observation_available_ ||
        (status_!=CONFIG_OK && status_!=CONFIG_ABSENT)) return CONFIG_CONFLICT;
    // Preserve the original content-based cross-call contract for this
    // convenience API. The currently held identity becomes the journal's
    // strict preimage; the explicit installer API never takes this path.
    SettingsObservation current={};
    {
        DirectoryCustody parents; if (!parents.Acquire(path_,"LSS.ini")) return CONFIG_UNSAFE_PATH;
        ConfigurationMutex mutex; if (!mutex.Acquire(parents.MutexRoot(path_))) return CONFIG_CONFLICT;
        if (!FileId(parents.Parent(),true,&current.parent)) return CONFIG_UNSAFE_PATH;
        if (loaded_absent_) {
            if (Inspect(parents.Parent(),path_)!=PATH_ABSENT) return CONFIG_CONFLICT;
            current.presence=SETTINGS_ABSENT;
        } else {
            OwnedHandle file; bool present=false; Buffers scratch(1u);
            if (!scratch.data) return CONFIG_IO_FAILED;
            if (!OpenOptional(parents.Parent(),path_,&file,&present) || !present ||
                !HeldObservation(file.value,current.parent,scratch.at(0u),&current) ||
                strcmp(current.sha256,loaded_hash_)) return CONFIG_CONFLICT;
        }
    }
    SettingsPreparedCommit prepared={};
    SettingsStatus result=PrepareCommitInternal(candidate,expected_revision,current,&prepared,report,true);
    if (result!=CONFIG_OK) return AbortFailedCommit(result);
    SettingsStagedCommit staged={};
    result=StageCommit(prepared,&staged); if (result!=CONFIG_OK) return AbortFailedCommit(result);
    result=PublishStaged(staged); if (result!=CONFIG_OK) return AbortFailedCommit(result);
    result=FinishStaged(staged); return result==CONFIG_OK ? result : AbortFailedCommit(result);
}

namespace {
bool RecoveryV1(HANDLE file, bool canonical, unsigned char* bytes, unsigned char* rewritten) {
    unsigned size=0u;
    if (!ReadHeld(file,bytes,&size)) return false;
    LastStandSettings parsed=DefaultLastStandSettings(); LastStandSettingsOrigins origins={}; SettingsReport report={};
    if (settings_detail::ReadV1WithOrigins(bytes,size,0,&parsed,&origins,&report)!=CONFIG_OK) return false;
    if (!canonical) return true;
    unsigned written=0u;
    return settings_detail::WriteV1WithOrigins(parsed,&origins,rewritten,kSettingsReadMax,&written) &&
           written==size && (!size || memcmp(bytes,rewritten,size)==0);
}
enum RecoveryObject { RECOVERY_MISSING, RECOVERY_OLD, RECOVERY_NEW, RECOVERY_FOREIGN };
RecoveryObject ClassifyRecovery(const SettingsObservation& observation, const ConfigJournal& journal) {
    if (journal.old_present && SameId(observation.file,journal.old_file) &&
        observation.byte_count==journal.old_bytes && !strcmp(observation.sha256,journal.old_hash)) return RECOVERY_OLD;
    if (journal.has_staged && SameId(observation.file,journal.staged_file) &&
        observation.byte_count==journal.planned_bytes && !strcmp(observation.sha256,journal.planned_hash))
        return RECOVERY_NEW;
    return RECOVERY_FOREIGN;
}
bool RecoverySlotMatches(HANDLE parent, const char* path, OwnedHandle* held,
                         const SettingsObservation* expected, unsigned char* scratch) {
    if (!expected) return !held && Inspect(parent,path)==PATH_ABSENT;
    return held && held->value!=INVALID_HANDLE_VALUE &&
           NameMatchesHeld(parent,path,held->value,expected->file) &&
           HeldMatches(held->value,*expected,scratch);
}

} // namespace

SettingsStatus ConfigurationService::Recover(SettingsRecoveryOutcome* outcome) {
    if (!outcome || (plan_ && plan_->phase)) return CONFIG_CONFLICT;
    DiscardPlan();
    snapshot_=DefaultLastStandSettings(); origins_available_=false;
    loaded_observation_available_=false; loaded_absent_=false;
    loaded_hash_[0]=0; ++revision_; status_=CONFIG_CONFLICT;
    DirectoryCustody parents; if (!parents.Acquire(path_,"LSS.ini")) return CONFIG_UNSAFE_PATH;
    ConfigurationMutex mutex; if (!mutex.Acquire(parents.MutexRoot(path_))) return CONFIG_CONFLICT;
    SettingsFileId parent_id={}; if (!FileId(parents.Parent(),true,&parent_id)) return CONFIG_UNSAFE_PATH;
    char journal_path[kSettingsPathMax+32], temp_path[kSettingsPathMax+32], backup_path[kSettingsPathMax+32];
    if (!MakeAux(path_,".lss-journal",journal_path,sizeof(journal_path)) ||
        !MakeAux(path_,".lss-tmp",temp_path,sizeof(temp_path)) ||
        !MakeAux(path_,".lss-backup",backup_path,sizeof(backup_path))) return CONFIG_UNSAFE_PATH;
    const auto refuse=[this]() -> SettingsStatus { status_=CONFIG_RECOVERY_REQUIRED; return status_; };
    OwnedHandle journal, destination, temporary, backup;
    bool journal_present=false, destination_present=false, temp_present=false, backup_present=false;
    if (!OpenOptional(parents.Parent(),journal_path,&journal,&journal_present)) return refuse();
    if (!journal_present) {
        if (Inspect(parents.Parent(),temp_path)!=PATH_ABSENT || Inspect(parents.Parent(),backup_path)!=PATH_ABSENT)
            return refuse();
        *outcome=SETTINGS_RECOVERY_NONE; return CONFIG_OK;
    }
    Buffers memory(3u); if (!memory.data) return refuse();
    unsigned journal_size=0u; ConfigJournal record={}; SettingsFileId journal_id={};
    if (!FileId(journal.value,false,&journal_id) || !HasOnlyDefaultStream(journal.value) ||
        !ReadHeld(journal.value,memory.at(0u),&journal_size) ||
        !ParseJournal(memory.at(0u),journal_size,&record) || !SameId(record.journal,journal_id) ||
        !SameId(record.parent,parent_id) || record.journal.volume!=parent_id.volume ||
        (record.old_present && (record.old_file.volume!=parent_id.volume || SameId(record.old_file,journal_id))) ||
        (record.has_staged && (record.staged_file.volume!=parent_id.volume ||
         SameId(record.staged_file,journal_id) || (record.old_present && SameId(record.staged_file,record.old_file)))))
        return refuse();
    if (!OpenOptional(parents.Parent(),path_,&destination,&destination_present) ||
        !OpenOptional(parents.Parent(),temp_path,&temporary,&temp_present) ||
        !OpenOptional(parents.Parent(),backup_path,&backup,&backup_present)) return refuse();
    SettingsObservation dest_obs={}, temp_obs={}, backup_obs={};
    if ((destination_present && !HeldObservation(destination.value,parent_id,memory.at(1u),&dest_obs)) ||
        (temp_present && !HeldObservation(temporary.value,parent_id,memory.at(1u),&temp_obs)) ||
        (backup_present && !HeldObservation(backup.value,parent_id,memory.at(1u),&backup_obs))) return refuse();
    const RecoveryObject dest=destination_present ? ClassifyRecovery(dest_obs,record) : RECOVERY_MISSING;
    const RecoveryObject temp=temp_present ? ClassifyRecovery(temp_obs,record) : RECOVERY_MISSING;
    const RecoveryObject saved=backup_present ? ClassifyRecovery(backup_obs,record) : RECOVERY_MISSING;
    if (dest==RECOVERY_FOREIGN || (temp_present && temp!=RECOVERY_NEW) ||
        (backup_present && saved!=RECOVERY_OLD) ||
        (destination_present && SameId(dest_obs.file,journal_id)) ||
        (temp_present && SameId(temp_obs.file,journal_id)) ||
        (backup_present && SameId(backup_obs.file,journal_id))) return refuse();
    if ((destination_present && !RecoveryV1(destination.value,dest==RECOVERY_NEW,memory.at(1u),memory.at(2u))) ||
        (temp_present && !RecoveryV1(temporary.value,true,memory.at(1u),memory.at(2u))) ||
        (backup_present && !RecoveryV1(backup.value,false,memory.at(1u),memory.at(2u)))) return refuse();

    bool remove_dest=false, restore_backup=false, remove_temp=false, keep_new=false;
    if (!record.has_staged) {
        if (temp_present || backup_present ||
            (record.old_present ? dest!=RECOVERY_OLD : dest!=RECOVERY_MISSING)) return refuse();
    } else if (!record.old_present) {
        if (backup_present) return refuse();
        if (dest==RECOVERY_MISSING && (temp==RECOVERY_MISSING || temp==RECOVERY_NEW))
            remove_temp=temp_present;
        else if (dest==RECOVERY_NEW && temp==RECOVERY_MISSING) remove_dest=true;
        else return refuse();
    } else if (dest==RECOVERY_OLD && !backup_present &&
               (temp==RECOVERY_MISSING || temp==RECOVERY_NEW)) remove_temp=temp_present;
    else if (dest==RECOVERY_MISSING && saved==RECOVERY_OLD &&
             (temp==RECOVERY_MISSING || temp==RECOVERY_NEW)) {
        restore_backup=true; remove_temp=temp_present;
    } else if (dest==RECOVERY_NEW && saved==RECOVERY_OLD && temp==RECOVERY_MISSING) {
        remove_dest=true; restore_backup=true;
    } else if (dest==RECOVERY_NEW && !backup_present && temp==RECOVERY_MISSING) keep_new=true;
    else return refuse();

    SettingsObservation old_expected={}; old_expected.presence=SETTINGS_PRESENT; old_expected.parent=parent_id;
    old_expected.file=record.old_file; old_expected.byte_count=record.old_bytes;
    memcpy(old_expected.sha256,record.old_hash,65u);
    OwnedHandle* destination_slot=destination_present ? &destination : 0;
    OwnedHandle* temp_slot=temp_present ? &temporary : 0;
    OwnedHandle* backup_slot=backup_present ? &backup : 0;
    const SettingsObservation* destination_expected=destination_present ? &dest_obs : 0;
    const SettingsObservation* temp_expected=temp_present ? &temp_obs : 0;
    const SettingsObservation* backup_expected=backup_present ? &backup_obs : 0;
    // These are successive point-in-time checks, not an atomic namespace
    // snapshot against unrelated writers. Every mutation still uses held IDs
    // and no-overwrite renames, with the journal retained on any mismatch.
    const auto recheck=[&]() -> bool {
        SettingsFileId current_parent={};
        return FileId(parents.Parent(),true,&current_parent) && SameId(current_parent,parent_id) &&
            NameMatchesHeld(parents.Parent(),journal_path,journal.value,journal_id) &&
            HasOnlyDefaultStream(journal.value) &&
            EqualHeld(journal.value,memory.at(0u),journal_size,memory.at(1u)) &&
            RecoverySlotMatches(parents.Parent(),path_,destination_slot,destination_expected,memory.at(1u)) &&
            RecoverySlotMatches(parents.Parent(),temp_path,temp_slot,temp_expected,memory.at(1u)) &&
            RecoverySlotMatches(parents.Parent(),backup_path,backup_slot,backup_expected,memory.at(1u));
    };
    if (remove_dest) {
        if (VerifyPoint(13u) || !recheck() || !RemoveOwned(&destination)) return refuse();
        destination_slot=0; destination_expected=0;
        if (VerifyPoint(10u)) return refuse();
    }
    if (restore_backup) {
        if (VerifyPoint(14u) || !recheck() || !HeldMatches(backup.value,old_expected,memory.at(1u)) ||
            !RenameOwned(backup.value,path_) ||
            !FlushFileBuffers(backup.value) || !HeldMatches(backup.value,old_expected,memory.at(1u))) return refuse();
        destination_slot=&backup; destination_expected=&backup_obs; backup_slot=0; backup_expected=0;
        if (VerifyPoint(11u)) return refuse();
    }
    if (remove_temp) {
        if (VerifyPoint(15u) || !recheck() || !RemoveStaged(&temporary)) return refuse();
        temp_slot=0; temp_expected=0;
        if (VerifyPoint(12u)) return refuse();
    }
    if (VerifyPoint(16u) || !recheck() || !RemoveOwned(&journal)) return refuse();
    *outcome=keep_new ? SETTINGS_RECOVERED_NEW : SETTINGS_RECOVERED_OLD;
    return CONFIG_OK;
}
} // namespace lss
