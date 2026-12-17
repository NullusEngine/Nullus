#include "ArchiveWriter.h"

#include "Core/Filesystem/FileSystem.h"
#include "Core/Filesystem/FileSystemQuery.h"

#include "Filesystem/FileSystemQuery.h"

#include <algorithm>
#include <cstring>
#include <fstream>

#if defined(NLS_BUILD_HAS_ZLIB)
#include <zlib.h>
#endif

namespace NLS::Build
{
namespace
{
constexpr uint32_t kLocalFileHeaderSignature = 0x04034b50u;
constexpr uint32_t kCentralDirectorySignature = 0x02014b50u;
constexpr uint32_t kEndOfCentralDirectorySignature = 0x06054b50u;

void AppendU16(std::vector<uint8_t>& bytes, const uint16_t value)
{
    bytes.push_back(static_cast<uint8_t>(value & 0xFFu));
    bytes.push_back(static_cast<uint8_t>((value >> 8u) & 0xFFu));
}

void AppendU32(std::vector<uint8_t>& bytes, const uint32_t value)
{
    for (uint32_t shift = 0u; shift < 32u; shift += 8u)
        bytes.push_back(static_cast<uint8_t>((value >> shift) & 0xFFu));
}

uint32_t ComputeCrc32(const uint8_t* bytes, const size_t byteCount)
{
#if defined(NLS_BUILD_HAS_ZLIB)
    return static_cast<uint32_t>(crc32(0u, bytes, static_cast<uInt>(byteCount)));
#else
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t index = 0u; index < byteCount; ++index)
    {
        crc ^= bytes[index];
        for (uint32_t bit = 0u; bit < 8u; ++bit)
            crc = (crc >> 1u) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xFFFFFFFFu;
#endif
}

bool ReadWholeFile(const std::filesystem::path& path, std::vector<uint8_t>& bytes)
{
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream)
        return false;
    const auto end = stream.tellg();
    if (end < 0)
        return false;
    bytes.resize(static_cast<size_t>(end));
    stream.seekg(0, std::ios::beg);
    if (!bytes.empty())
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(stream) || stream.eof();
}

bool DeflateBuffer(const std::vector<uint8_t>& input, std::vector<uint8_t>& output)
{
#if defined(NLS_BUILD_HAS_ZLIB)
    z_stream stream {};
    if (deflateInit2(&stream, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return false;

    output.resize(static_cast<size_t>(deflateBound(&stream, static_cast<uLong>(input.size()))));
    stream.next_in = const_cast<Bytef*>(input.data());
    stream.avail_in = static_cast<uInt>(input.size());
    stream.next_out = output.data();
    stream.avail_out = static_cast<uInt>(output.size());
    const auto result = deflate(&stream, Z_FINISH);
    const auto produced = stream.total_out;
    deflateEnd(&stream);
    if (result != Z_STREAM_END)
        return false;
    output.resize(static_cast<size_t>(produced));
    return true;
#else
    (void)input;
    (void)output;
    return false;
#endif
}
} // namespace

ZipArchiveWriter::ZipArchiveWriter(std::filesystem::path destination)
    : m_destination(std::move(destination))
{
}

bool ZipArchiveWriter::AddFile(
    const std::string& archivePath,
    const std::filesystem::path& sourcePath,
    std::string* error,
    const bool executable)
{
    if (archivePath.empty())
    {
        if (error != nullptr)
            *error = "zip: empty archive path";
        return false;
    }
    std::vector<uint8_t> raw;
    if (!ReadWholeFile(sourcePath, raw))
    {
        if (error != nullptr)
            *error = "zip: cannot read '" + sourcePath.string() + "'";
        return false;
    }

    Entry entry;
    entry.archivePath = archivePath;
    entry.executable = executable;
    entry.crc = ComputeCrc32(raw.data(), raw.size());
    entry.rawSize = raw.size();

    std::vector<uint8_t> compressed;
    if (!raw.empty() && DeflateBuffer(raw, compressed) && compressed.size() < raw.size())
    {
        entry.compressed = true;
        entry.storedSize = compressed.size();
        m_payloads.push_back(std::move(compressed));
    }
    else
    {
        entry.compressed = false;
        entry.storedSize = raw.size();
        m_payloads.push_back(std::move(raw));
    }
    m_entries.push_back(std::move(entry));
    return true;
}

bool ZipArchiveWriter::AddDirectory(
    const std::string& archivePrefix,
    const std::filesystem::path& sourceDirectory,
    std::string* error,
    const std::function<bool(const std::string&)>& executable)
{
    // `directoryError` is kept: the iterator below takes it and breaks on failure.
    std::error_code directoryError;
    // "missing" was previously said for every failure; a directory present but unreadable is a
    // different problem and the message now says which.
    const NLS::Core::StatusResult directoryStatus =
        NLS::Core::FilesystemQuery::IsDirectory(sourceDirectory);
    if (!directoryStatus.Ok() || !directoryStatus.value)
    {
        if (error != nullptr)
            *error = directoryStatus.error == NLS::Core::kFileSystemErrorNotFound
                ? "zip: directory missing '" + sourceDirectory.string() + "'"
                : "zip: directory unreadable '" + sourceDirectory.string() + "' (" +
                    NLS::Core::FilesystemQuery::DescribeError(directoryStatus.error) + ")";
        return false;
    }
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(sourceDirectory, directoryError))
    {
        if (directoryError)
            break;
        if (entry.is_regular_file())
            files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());

    auto prefix = archivePrefix;
    while (!prefix.empty() && prefix.back() == '/')
        prefix.pop_back();
    for (const auto& file : files)
    {
        std::error_code relativeError;
        const auto relative = std::filesystem::relative(file, sourceDirectory, relativeError);
        if (relativeError)
            continue;
        auto archivePath = relative.generic_string();
        if (!prefix.empty())
            archivePath = prefix + "/" + archivePath;
        if (!AddFile(
                archivePath,
                file,
                error,
                executable != nullptr && executable(archivePath)))
        {
            return false;
        }
    }
    return true;
}

bool ZipArchiveWriter::Write(std::string* error)
{
    if (m_entries.size() > 0xFFFFu)
    {
        if (error != nullptr)
            *error = "zip: more than 65535 entries requires ZIP64, which is not supported";
        return false;
    }
    // Create the parent through the facade so a failure is reported here rather than surfacing later
    // as an opaque ofstream failure.
    if (!m_destination.parent_path().empty())
    {
        std::string directoryDiagnostics;
        if (!NLS::Core::GetFileSystem().CreatePath(m_destination.parent_path().string(),
                &directoryDiagnostics))
        {
            if (error != nullptr)
                *error = "zip: cannot create directory '" + m_destination.parent_path().string() +
                    "' (" + directoryDiagnostics + ")";
            return false;
        }
    }

    const auto temporary = m_destination.string() + ".tmp";
    // A leftover temporary from an interrupted run is removed, and a failure here is deliberately
    // not fatal: the ofstream below truncates anyway, so a refusal to delete it would only add noise.
    std::error_code removeError;
    (void)NLS::Core::GetFileSystem().Delete(temporary, /*recurse=*/false);
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        if (error != nullptr)
            *error = "zip: cannot create '" + temporary + "'";
        return false;
    }

    // Fixed DOS timestamp (1980-01-01) keeps archived bytes deterministic.
    constexpr uint16_t kDosTime = 0u;
    constexpr uint16_t kDosDate = 0x0021u;

    const auto exceedsZip32 = [&output]()
    {
        const auto position = output.tellp();
        return position < 0 || static_cast<uint64_t>(position) > 0xFFFFFFFFull;
    };

    std::vector<uint8_t> header;
    for (size_t index = 0u; index < m_entries.size(); ++index)
    {
        auto& entry = m_entries[index];
        entry.localHeaderOffset = static_cast<uint64_t>(output.tellp());
        header.clear();
        AppendU32(header, kLocalFileHeaderSignature);
        AppendU16(header, 20u);                         // version needed
        AppendU16(header, 0u);                          // flags
        AppendU16(header, entry.compressed ? 8u : 0u);  // method
        AppendU16(header, kDosTime);
        AppendU16(header, kDosDate);
        AppendU32(header, entry.crc);
        AppendU32(header, static_cast<uint32_t>(entry.storedSize));
        AppendU32(header, static_cast<uint32_t>(entry.rawSize));
        AppendU16(header, static_cast<uint16_t>(entry.archivePath.size()));
        AppendU16(header, 0u);                          // extra length
        output.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
        output.write(entry.archivePath.data(), static_cast<std::streamsize>(entry.archivePath.size()));
        const auto& payload = m_payloads[index];
        if (!payload.empty())
            output.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
        if (!output)
        {
            if (error != nullptr)
                *error = "zip: write failed";
            return false;
        }
    }

    if (exceedsZip32())
    {
        if (error != nullptr)
            *error = "zip: archive exceeds 4 GiB; ZIP64 output is not supported";
        return false;
    }

    const auto centralDirectoryOffset = static_cast<uint64_t>(output.tellp());
    for (const auto& entry : m_entries)
    {
        header.clear();
        AppendU32(header, kCentralDirectorySignature);
        // Unix (3) host, ZIP 2.0. The high 16 bits of the external attributes
        // carry st_mode so unzip restores the executable bit on Linux/macOS.
        AppendU16(header, 0x0314u);                     // version made by
        AppendU16(header, 20u);                         // version needed
        AppendU16(header, 0u);                          // flags
        AppendU16(header, entry.compressed ? 8u : 0u);  // method
        AppendU16(header, kDosTime);
        AppendU16(header, kDosDate);
        AppendU32(header, entry.crc);
        AppendU32(header, static_cast<uint32_t>(entry.storedSize));
        AppendU32(header, static_cast<uint32_t>(entry.rawSize));
        AppendU16(header, static_cast<uint16_t>(entry.archivePath.size()));
        AppendU16(header, 0u);                          // extra length
        AppendU16(header, 0u);                          // comment length
        AppendU16(header, 0u);                          // disk number
        AppendU16(header, 0u);                          // internal attributes
        AppendU32(header, (entry.executable ? 0100755u : 0100644u) << 16u);
        AppendU32(header, static_cast<uint32_t>(entry.localHeaderOffset));
        output.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
        output.write(entry.archivePath.data(), static_cast<std::streamsize>(entry.archivePath.size()));
    }

    const auto centralDirectorySize = static_cast<uint64_t>(output.tellp()) - centralDirectoryOffset;
    if (centralDirectoryOffset > 0xFFFFFFFFull || centralDirectorySize > 0xFFFFFFFFull)
    {
        if (error != nullptr)
            *error = "zip: archive exceeds 4 GiB; ZIP64 output is not supported";
        return false;
    }
    header.clear();
    AppendU32(header, kEndOfCentralDirectorySignature);
    AppendU16(header, 0u);
    AppendU16(header, 0u);
    AppendU16(header, static_cast<uint16_t>(m_entries.size()));
    AppendU16(header, static_cast<uint16_t>(m_entries.size()));
    AppendU32(header, static_cast<uint32_t>(centralDirectorySize));
    AppendU32(header, static_cast<uint32_t>(centralDirectoryOffset));
    AppendU16(header, 0u);
    output.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    output.flush();
    if (!output)
    {
        if (error != nullptr)
            *error = "zip: finalise failed";
        return false;
    }
    output.close();

    // ORDER IS LOAD-BEARING, and the previous code had it backwards: it removed the destination
    // BEFORE renaming the temporary into place, so a crash between the two left NO archive -- the old
    // one gone and the new one not yet moved in.
    //
    // Three renames, because std::filesystem::rename does not overwrite an existing file on Windows:
    //   1. temporary -> destination.new      (safe: this code owns .new, no reader uses it)
    //   2. destination -> destination.old    (best-effort: nothing to displace on a first commit)
    //   3. destination.new -> destination    (on failure, .old is restored)
    // then .old is removed only once the new archive is confirmed in place.
    //
    // Every interruption point leaves a readable archive at .new, .old or the destination.
    const std::string incoming = m_destination.string() + ".new";
    const std::string displaced = m_destination.string() + ".old";

    // The result was discarded even before the rename below was converted; the error_code existed only to buy the
    // non-throwing overload.
    (void)NLS::Core::GetFileSystem().Delete(incoming, /*recurse=*/false);
    // AtomicMove: the first step of the commit sequence. A copy fallback would leave the archive in two places,
    // which is the state the .new/.old scheme exists to avoid.
    std::string incomingMoveDiagnostics;
    if (!NLS::Core::GetFileSystem().AtomicMove(temporary, incoming, &incomingMoveDiagnostics))
    {
        (void)NLS::Core::GetFileSystem().Delete(temporary, /*recurse=*/false);
        if (error != nullptr)
            *error = "zip: cannot commit '" + m_destination.string() + "'";
        return false;
    }

    // displaceError is still needed by the existence probe below, so it stays declared even though this
    // removal's own result is dropped (the .old file is overwritten deliberately).
    std::error_code displaceError;
    (void)NLS::Core::GetFileSystem().Delete(displaced, /*recurse=*/false);
    // The result was NOT inspected in the original either: a failure here surfaces at the next step, which then
    // restores .old. Keeping the result dropped preserves that.
    if (std::filesystem::exists(m_destination, displaceError))
        (void)NLS::Core::GetFileSystem().AtomicMove(m_destination.string(), displaced, nullptr);

    std::error_code finalError;
    std::string finalMoveDiagnostics;
    if (!NLS::Core::GetFileSystem().AtomicMove(incoming, m_destination.string(), &finalMoveDiagnostics))
    {
        // The previous archive is still at .old, so restore it and drop the incoming file.
        // Restored best-effort; the caller is told the commit failed either way, and the .old file remains on disk
        // as the recoverable copy. The original did not inspect this result either.
        (void)NLS::Core::GetFileSystem().AtomicMove(displaced, m_destination.string(), nullptr);
        (void)NLS::Core::GetFileSystem().Delete(incoming, /*recurse=*/false);
        if (error != nullptr)
            *error = "zip: cannot commit '" + m_destination.string() + "'";
        return false;
    }

    // Only after the new archive is confirmed in place is the displaced one discarded.
    std::error_code cleanupError;
    (void)NLS::Core::GetFileSystem().Delete(displaced, /*recurse=*/false);
    return true;
}
} // namespace NLS::Build
