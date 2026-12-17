#include "Filesystem/VirtualFileSystemTypes.h"
#include "Filesystem/FileSystemHandler.h"
#include "Filesystem/FileSystemEntry.h"

#include <cstring>

namespace NLS::Core
{
FileEntryData::~FileEntryData()
{
    // The handler owns the per-entry state; it must be told before the data disappears. This is what
    // DestroyFileEntry is for, and skipping it would leak whatever the handler attached.
    if (m_handler != nullptr)
        m_handler->DestroyFileEntry(*this);
}

FileEntryData::FileEntryData(const FileEntryData& other)
    : m_handler(other.m_handler)
    , m_accessorHandler(other.m_accessorHandler)
    , m_lastError(other.m_lastError)
{
    std::memcpy(m_path, other.m_path, sizeof(m_path));

    // The private state is NOT copied: it belongs to the handler for the OTHER entry, and two entries
    // pointing at the same slot would both try to release it. A copy starts unattached and the handler
    // re-initialises it through InitializeFileEntry.
    m_HandlerData = nullptr;
    m_AccessorData = nullptr;

    if (m_handler != nullptr)
        m_handler->InitializeFileEntry(*this);
}

FileEntryData& FileEntryData::operator=(const FileEntryData& other)
{
    if (this == &other)
        return *this;

    if (m_handler != nullptr)
        m_handler->DestroyFileEntry(*this);

    m_handler = other.m_handler;
    m_accessorHandler = other.m_accessorHandler;
    m_lastError = other.m_lastError;
    std::memcpy(m_path, other.m_path, sizeof(m_path));
    m_HandlerData = nullptr;
    m_AccessorData = nullptr;

    if (m_handler != nullptr)
        m_handler->InitializeFileEntry(*this);

    return *this;
}
} // namespace NLS::Core
