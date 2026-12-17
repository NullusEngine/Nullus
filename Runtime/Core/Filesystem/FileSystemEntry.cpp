#include "Filesystem/FileSystemEntry.h"
#include "Filesystem/FileSystem.h"
#include "Filesystem/FileSystemHandler.h"

#include <cstdio>
#include <cstring>

namespace NLS::Core
{
namespace
{
// Record that an operation could not run because the entry has no handler, rather than dereferencing null.
bool ReportNoHandler(const FileEntryData& data)
{
    data.m_lastError = kFileSystemErrorInvalidPath;
    return false;
}

// A handler that fails without recording a reason must not leave the entry reporting success.
//
// The defaulted handler bodies set m_lastError themselves, but a CONCRETE handler that overrides an
// operation and returns false without touching it would otherwise leave LastError() == Success after a
// failure -- which a caller would read as "the operation worked". The entry cannot assume every handler
// records its own reason, so it fills in the only fact it has: the operation failed, and why is unknown.
// Deliberately not kFileSystemErrorNotSupported, because the entry does not know the operation was
// unsupported -- only that it failed.
bool RecordFailureIfUnset(const FileEntryData& data, const bool result)
{
    if (!result && data.m_lastError == kFileSystemErrorSuccess)
        data.m_lastError = kFileSystemErrorUnknown;
    return result;
}
} // namespace

// ------------------------------------------------------------------ FileAccessor

FileAccessor::FileAccessor() = default;
FileAccessor::~FileAccessor()
{
    if (m_data.m_accessorHandler != nullptr)
        m_data.m_accessorHandler->Close(m_data);
}

bool FileAccessor::Open(FileSystemEntry& entry, const FilePermission permissions,
    const FileAutoBehavior behavior)
{
    m_data = entry.GetData();
    if (m_data.m_accessorHandler == nullptr)
    {
        // Some sources serve both roles with one class, so a handler that did not install a separate
        // accessor handler is still usable.
        if (m_data.m_handler != nullptr)
            m_data.m_accessorHandler = m_data.m_handler;
        else
            return ReportNoHandler(m_data);
    }
    return RecordFailureIfUnset(m_data, m_data.m_accessorHandler->Open(m_data, permissions, behavior));
}

bool FileAccessor::Open(const char* path, const FilePermission permissions,
    const FileAutoBehavior behavior)
{
    FileSystemEntry entry(path);
    return Open(entry, permissions, behavior);
}

bool FileAccessor::Write(const uint64_t at, const uint64_t size, const void* buffer, uint64_t* actual)
{
    if (m_data.m_accessorHandler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_accessorHandler->Write(m_data, at, size, const_cast<void*>(buffer), actual));
}

bool FileAccessor::Write(const uint64_t size, const void* buffer, uint64_t* actual)
{
    if (m_data.m_accessorHandler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_accessorHandler->Write(m_data, size, const_cast<void*>(buffer), actual));
}

bool FileAccessor::Read(const uint64_t from, const uint64_t count, void* buffer, uint64_t* actual)
{
    if (m_data.m_accessorHandler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_accessorHandler->Read(m_data, from, count, buffer, actual));
}

bool FileAccessor::Read(const uint64_t size, void* buffer, uint64_t* actual)
{
    if (m_data.m_accessorHandler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_accessorHandler->Read(m_data, size, buffer, actual));
}

uint64_t FileAccessor::Position() const
{
    return m_data.m_accessorHandler != nullptr ? m_data.m_accessorHandler->Position(m_data) : 0u;
}

bool FileAccessor::Seek(const int64_t offset, const FileOrigin origin)
{
    if (m_data.m_accessorHandler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_accessorHandler->Seek(m_data, offset, origin));
}

uint64_t FileAccessor::Size() const
{
    return m_data.m_accessorHandler != nullptr ? m_data.m_accessorHandler->Size(m_data) : 0u;
}

bool FileAccessor::SetLength(const uint64_t newSize)
{
    if (m_data.m_accessorHandler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_accessorHandler->SetLength(m_data, newSize));
}

bool FileAccessor::Close()
{
    if (m_data.m_accessorHandler == nullptr)
        return false;
    return RecordFailureIfUnset(m_data, m_data.m_accessorHandler->Close(m_data));
}

// ------------------------------------------------------------------ FileSystemEntry

FileSystemEntry::FileSystemEntry() = default;

FileSystemEntry::FileSystemEntry(const FileEntryData& data) : m_data(data) {}

FileSystemEntry::FileSystemEntry(const char* path) : m_data()
{
    Set(path);
}

FileSystemEntry::FileSystemEntry(const char* path, FileSystemHandler& handler) : m_data()
{
    if (path != nullptr)
    {
        const size_t length = std::strlen(path);
        if (length < sizeof(m_data.m_path))
        {
            std::memcpy(m_data.m_path, path, length);
            m_data.m_path[length] = '\0';
        }
    }
    m_data.m_handler = &handler;
    handler.InitializeFileEntry(m_data);
}

FileSystemEntry::FileSystemEntry(const FileSystemEntry& other) : m_data(other.m_data) {}

const char* FileSystemEntry::Filename() const
{
    if (m_data.m_handler == nullptr)
        return nullptr;
    return m_data.m_handler->Filename(m_data);
}

bool FileSystemEntry::Parent(FileSystemEntry* outParent) const
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);

    std::string parentPath;
    if (!m_data.m_handler->Parent(m_data, parentPath) || parentPath.empty())
        return false;

    if (outParent != nullptr)
        outParent->Set(parentPath.c_str());
    return true;
}

bool FileSystemEntry::IsDir() const
{
    return m_data.m_handler != nullptr && m_data.m_handler->IsDir(m_data);
}

bool FileSystemEntry::IsSymLink() const
{
    return m_data.m_handler != nullptr && m_data.m_handler->IsSymLink(m_data);
}

bool FileSystemEntry::IsReadOnly() const
{
    return m_data.m_handler != nullptr && m_data.m_handler->IsReadOnly(m_data);
}

bool FileSystemEntry::Target(FileSystemEntry& resolved) const
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);
    // A false return here means "not a symlink", which is an answer rather than a failure.
    return m_data.m_handler->Target(m_data, resolved);
}

uint64_t FileSystemEntry::Size() const
{
    if (m_data.m_handler == nullptr || m_data.m_accessorHandler == nullptr)
        return 0u;
    return RecordFailureIfUnset(m_data, m_data.m_accessorHandler->Size(m_data));
}

FileTimestamp FileSystemEntry::LastModified() const
{
    if (m_data.m_handler == nullptr)
        return FileTimestamp{};
    return m_data.m_handler->LastModified(m_data);
}

bool FileSystemEntry::IsHidden() const
{
    return m_data.m_handler != nullptr && m_data.m_handler->IsHidden(m_data);
}

bool FileSystemEntry::IsLocked()
{
    return m_data.m_handler != nullptr && m_data.m_handler->IsLocked(m_data);
}

bool FileSystemEntry::IsLocal() const
{
    // A source that virtualizes bytes answers ToLocal; one that does not serve them from local storage.
    std::string localPath;
    uint64_t offset = 0u;
    uint64_t size = 0u;
    if (m_data.m_handler != nullptr && m_data.m_handler->ToLocal(m_data, localPath, offset, size))
        return false;
    return true;
}

bool FileSystemEntry::Touch()
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_handler->Touch(m_data));
}

bool FileSystemEntry::Lock(const FileLockMode lockMode, FileAccessor* outAccessor)
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);
    if (!m_data.m_handler->Lock(m_data, lockMode))
        return false;
    if (outAccessor != nullptr)
        return outAccessor->Open(*this, kReadWritePermission, kNormalBehavior);
    return true;
}

bool FileSystemEntry::SetFlags(const uint32_t attributeMask, const uint32_t attributeValue)
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_handler->SetFlags(m_data, attributeMask, attributeValue));
}

bool FileSystemEntry::SetReadOnly(const bool readOnly)
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_handler->SetReadOnly(m_data, readOnly));
}

bool FileSystemEntry::CreateAsFile()
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_handler->CreateAsFile(m_data));
}

bool FileSystemEntry::CreateAsDir()
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_handler->CreateAsDir(m_data));
}

bool FileSystemEntry::CopyTo(FileSystemEntry& to, const FileSystemCopyMoveFlags flags)
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);

    // Honour the overwrite/backup promises the flags make.
    if ((flags & kCopyMoveSkipIfExists) != 0 && to.Exists())
        return true;
    if (to.Exists())
    {
        if ((flags & kCopyMoveDeleteIfExists) != 0)
        {
            if (!to.Delete(true))
                return false;
        }
        else if ((flags & kCopyMoveBackupInPlace) == 0)
        {
            // Neither delete nor skip was requested, and the destination is in the way.
            m_data.m_lastError = kFileSystemErrorAlreadyExists;
            return false;
        }
    }

    return RecordFailureIfUnset(m_data, m_data.m_handler->Copy(m_data, to.m_data));
}

bool FileSystemEntry::Delete(const bool recurse)
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_handler->Delete(m_data, recurse));
}

bool FileSystemEntry::MoveToTrash()
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_handler->MoveToTrash(m_data));
}

bool FileSystemEntry::Exists() const
{
    return m_data.m_handler != nullptr && m_data.m_handler->Exists(m_data);
}

bool FileSystemEntry::FolderExists() const
{
    // Both conditions, not just Exists(): a regular file at this path must not satisfy a caller that
    // needs a directory.
    return Exists() && IsDir();
}

NLS::Guid FileSystemEntry::GetAssetGUID() const
{
    if (m_data.m_handler == nullptr)
        return {};
    return m_data.m_handler->GetAssetGUID(m_data);
}

bool FileSystemEntry::MakeLocal(const bool overwriteIfAlreadyExistsLocally)
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_handler->MakeLocal(m_data, overwriteIfAlreadyExistsLocally));
}

bool FileSystemEntry::ToLocal(std::string& localPath, uint64_t& offset, uint64_t& size) const
{
    if (m_data.m_handler == nullptr)
        return false;
    // A false return here means "not virtualized; the bytes are where the path says", which is an
    // answer rather than a failure.
    return m_data.m_handler->ToLocal(m_data, localPath, offset, size);
}

bool FileSystemEntry::HasFastHash(Hash128& fastHash)
{
    if (m_data.m_handler == nullptr)
        return false;
    // A false return here means "no fast hash stored", which is an answer rather than a failure, so it
    // must not record an error on the entry.
    return m_data.m_handler->HasFastHash(m_data, fastHash);
}

bool FileSystemEntry::Move(FileSystemEntry& destination, const FileSystemCopyMoveFlags flags)
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);

    if (AtomicMove(destination))
        return true;

    // Only an unsupported atomic move justifies the fallback. Any OTHER failure is a real failure, and
    // doing a non-atomic copy for a caller who asked for atomicity would be the wrong repair.
    if (m_data.m_lastError != kFileSystemErrorNotSupported)
        return false;

    return MoveByCopying(destination, flags);
}

bool FileSystemEntry::MoveByCopying(FileSystemEntry& destination, const FileSystemCopyMoveFlags flags)
{
    if (!CopyTo(destination, flags))
        return false;
    if (!Delete(true))
    {
        // The source could not be removed after a successful copy. Report it: leaving both copies behind
        // while returning success would make a caller believe the move completed.
        return false;
    }
    return true;
}

bool FileSystemEntry::AtomicMove(FileSystemEntry& destination)
{
    if (m_data.m_handler == nullptr)
        return ReportNoHandler(m_data);
    return RecordFailureIfUnset(m_data, m_data.m_handler->AtomicMove(m_data, destination.m_data));
}

void FileSystemEntry::Set(const char* path)
{
    if (path == nullptr)
    {
        m_data.m_lastError = kFileSystemErrorInvalidPath;
        return;
    }
    const size_t length = std::strlen(path);
    if (length == 0u || length >= sizeof(m_data.m_path))
    {
        m_data.m_lastError = kFileSystemErrorInvalidPath;
        return;
    }

    // The caller may pass Path() from this entry, so retain it before releasing
    // the old handler's state. The filesystem owns the selected handler.
    const std::string newPath(path, length);
    auto* handler = GetFileSystem().GetHandlerForPath(newPath.c_str());
    if (handler == nullptr)
    {
        m_data.m_lastError = kFileSystemErrorInvalidPath;
        return;
    }
    m_data = FileEntryData{};
    std::memcpy(m_data.m_path, newPath.data(), length);
    m_data.m_path[length] = '\0';
    m_data.m_handler = handler;
    handler->InitializeFileEntry(m_data);
}
} // namespace NLS::Core
