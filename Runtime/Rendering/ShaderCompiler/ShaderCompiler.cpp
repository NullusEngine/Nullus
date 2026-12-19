#include "Rendering/ShaderCompiler/ShaderCompiler.h"

#include "Core/Filesystem/FileSystemQuery.h"

#include "Core/Filesystem/FileSystem.h"
#include <Platform/SystemInfo.h>

#include "Rendering/ShaderCompiler/ShaderCacheDatabase.h"
#include "Rendering/ShaderCompiler/ShaderIncludeDirective.h"
#include "Containers/Map.h"
#include "Profiling/Profiler.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <utility>

#if defined(_WIN32)
#include <Windows.h>
#include <stdio.h>
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace NLS::Render
{
	namespace
	{
		constexpr const char* kDxcArgumentSchemaVersion =
				"dxc-args-v5-vulkan-auto-binding-shifts";

		using ShaderReflection = ShaderReflection;
		using ShaderPropertyDesc = ShaderPropertyDesc;
		using ShaderConstantBufferDesc = ShaderConstantBufferDesc;

		ShaderStageMask ToShaderStageMask(const ShaderCompilationStage stage)
		{
			switch (stage)
			{
			case ShaderCompilationStage::Vertex: return ShaderStageMask::Vertex;
			case ShaderCompilationStage::Compute: return ShaderStageMask::Compute;
			case ShaderCompilationStage::Pixel:
			default:
				return ShaderStageMask::Fragment;
			}
		}
		using ShaderCBufferMemberDesc = ShaderCBufferMemberDesc;
		using ShaderResourceKind = ShaderResourceKind;
		using UniformType = UniformType;

		std::string QuoteCommandArgument(const std::string& value)
		{
			if (value.empty())
				return "\"\"";

			const bool needsQuotes = value.find_first_of(" \t\"") != std::string::npos;
			if (!needsQuotes)
				return value;

			std::string quoted = "\"";
			for (const char ch : value)
			{
				if (ch == '"')
					quoted += "\\\"";
				else
					quoted += ch;
			}
			quoted += "\"";
			return quoted;
		}

		std::filesystem::path ShaderFileSystemPath(const std::filesystem::path& path)
		{
#if defined(_WIN32)
			const auto& original = path.native();
			if (original.rfind(L"\\\\?\\", 0u) == 0u || original.rfind(L"\\\\.\\", 0u) == 0u)
				return path;
			if (path.is_absolute() && original.size() < 240u)
				return path;

			std::error_code error;
			auto absolute = std::filesystem::absolute(path, error);
			if (error)
				return path;
			absolute = absolute.lexically_normal();
			absolute.make_preferred();
			const auto& native = absolute.native();
			// A lock can contain owner.txt, so leave room for its child path as well.
			if (native.size() < 240u)
				return path;
			if (native.rfind(L"\\\\", 0u) == 0u)
				return std::filesystem::path(L"\\\\?\\UNC\\" + native.substr(2u));
			return std::filesystem::path(L"\\\\?\\" + native);
#else
			return path;
#endif
		}

		std::string Trim(std::string value)
		{
			const auto begin = value.find_first_not_of(" \t\r\n");
			if (begin == std::string::npos)
				return {};

			const auto end = value.find_last_not_of(" \t\r\n");
			return value.substr(begin, end - begin + 1);
		}

		std::string StripCommentPrefix(const std::string& line)
		{
			if (!line.empty() && line[0] == ';')
				return Trim(line.substr(1));
			return Trim(line);
		}

		std::string Quote(const std::filesystem::path& path)
		{
			return "\"" + path.string() + "\"";
		}

		std::string Quote(const std::string& value)
		{
			return "\"" + value + "\"";
		}

		std::string ReadTextFile(const std::filesystem::path& path)
		{
			std::ifstream stream(ShaderFileSystemPath(path), std::ios::binary);
			if (!stream)
				return {};

			std::ostringstream buffer;
			buffer << stream.rdbuf();
			return buffer.str();
		}

		bool WriteTextFile(const std::filesystem::path& path, const std::string& content)
		{
			std::ofstream stream(path, std::ios::binary | std::ios::trunc);
			if (!stream)
				return false;

			stream << content;
			return static_cast<bool>(stream);
		}

		bool WriteBinaryFile(const std::filesystem::path& path, const std::vector<uint8_t>& content)
		{
			std::ofstream stream(path, std::ios::binary | std::ios::trunc);
			if (!stream)
				return false;

			if (!content.empty())
				stream.write(reinterpret_cast<const char*>(content.data()), static_cast<std::streamsize>(content.size()));
			return static_cast<bool>(stream);
		}

		std::vector<uint8_t> ReadBinaryFile(const std::filesystem::path& path)
		{
			std::ifstream stream(ShaderFileSystemPath(path), std::ios::binary);
			if (!stream)
				return {};

			return std::vector<uint8_t>(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
		}

		uint64_t HashStringFNV1a(const std::string& value)
		{
			uint64_t hash = 1469598103934665603ull;
			for (const unsigned char c : value)
			{
				hash ^= static_cast<uint64_t>(c);
				hash *= 1099511628211ull;
			}

			return hash;
		}

		std::string ToHex(uint64_t value)
		{
			std::ostringstream stream;
			stream << std::hex << value;
			return stream.str();
		}

		std::string SanitizeArtifactPurpose(std::string_view value)
		{
			std::string sanitized;
			sanitized.reserve(value.size());
			for (const unsigned char ch : value)
			{
				if (std::isalnum(ch) || ch == '-' || ch == '_')
					sanitized.push_back(static_cast<char>(ch));
				else
					sanitized.push_back('_');
			}
			if (sanitized.empty())
				return "artifact";
			return sanitized;
		}

		bool TryCommitStagedShaderArtifact(
			const std::filesystem::path& temporaryPath,
			const std::filesystem::path& finalPath,
			std::string* diagnostics)
		{
			// The old code created the parent, then called error.clear() -- discarding the only signal
			// that the directory could not be made, so the rename below would report the failure and
			// point at the wrong operation. Reported here instead, with the directory named.
			{
				std::string directoryDiagnostics;
				if (!NLS::Core::GetFileSystem().CreatePath(finalPath.parent_path().string(),
						&directoryDiagnostics))
				{
					if (diagnostics != nullptr)
						*diagnostics = "Shader artifact directory could not be created: " +
							finalPath.parent_path().string() + " (" + directoryDiagnostics + ")";
					return false;
				}
			}

			const auto nativeFinalPath = ShaderFileSystemPath(finalPath);
			// Two atomic attempts; the message keeps naming the two paths and now carries the facade's reason.
			std::string renameDiagnostics;
			if (NLS::Core::GetFileSystem().AtomicMove(temporaryPath.string(),
					nativeFinalPath.string(), &renameDiagnostics))
				return true;

			(void)NLS::Core::GetFileSystem().Delete(nativeFinalPath.string(), /*recurse=*/false);
			if (NLS::Core::GetFileSystem().AtomicMove(temporaryPath.string(),
					nativeFinalPath.string(), &renameDiagnostics))
				return true;

			if (diagnostics != nullptr)
			{
				*diagnostics += "Failed to commit shader artifact from temporary path '" +
					temporaryPath.string() + "' to '" + finalPath.string() + "': " + renameDiagnostics + "\n";
			}
			return false;
		}

		uint64_t CurrentUnixTimeMilliseconds()
		{
			return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::system_clock::now().time_since_epoch()).count());
		}

		std::string DefaultShaderArtifactLockOwner()
		{
			std::ostringstream stream;
			stream << "pid=";
#if defined(_WIN32)
			stream << GetCurrentProcessId();
#else
			stream << "unknown";
#endif
			stream << ";thread=" << std::this_thread::get_id();
			return stream.str();
		}

		std::string ReadShaderArtifactLockOwner(const std::filesystem::path& lockPath)
		{
			std::ifstream stream(lockPath / "owner.txt", std::ios::binary);
			if (!stream)
				return {};

			return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
		}

		void WriteShaderArtifactLockOwner(
			const std::filesystem::path& lockPath,
			const ShaderArtifactLockOptions& options)
		{
			std::ofstream stream(lockPath / "owner.txt", std::ios::binary | std::ios::trunc);
			if (!stream)
				return;

			const auto owner = options.owner.empty()
				? DefaultShaderArtifactLockOwner()
				: options.owner;
			stream << "owner=" << owner << "\n";
			stream << "createdUnixMs=" << CurrentUnixTimeMilliseconds() << "\n";
		}

		bool IsShaderArtifactLockStale(
			const std::filesystem::path& lockPath,
			const ShaderArtifactLockOptions& options)
		{
			if (options.staleAfterMilliseconds == 0u)
				return false;

			std::error_code error;
			const auto writeTime = std::filesystem::last_write_time(lockPath, error);
			if (error)
				return false;

			const auto now = std::filesystem::file_time_type::clock::now();
			if (now < writeTime)
				return false;

			const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(now - writeTime);
			return age.count() >= options.staleAfterMilliseconds;
		}

		class ShaderArtifactLock final
		{
		public:
			ShaderArtifactLock(
				std::filesystem::path lockPath,
				ShaderArtifactLockOptions options = {},
				std::string* diagnostics = nullptr)
				: m_lockPath(std::move(lockPath))
				, m_options(std::move(options))
			{
				if (m_options.retryIntervalMilliseconds == 0u)
					m_options.retryIntervalMilliseconds = 1u;

				const auto deadline = std::chrono::steady_clock::now() +
					std::chrono::milliseconds(m_options.timeoutMilliseconds);
				do
				{
					std::error_code error;
					if (std::filesystem::create_directory(m_lockPath, error))
					{
						m_acquired = true;
						WriteShaderArtifactLockOwner(m_lockPath, m_options);
						return;
					}

					if (error && error != std::errc::file_exists)
						break;

					if (IsShaderArtifactLockStale(m_lockPath, m_options))
					{
						const std::string staleOwner = ReadShaderArtifactLockOwner(m_lockPath);
						// A stale lock is being cleared; the acquisition below reports the outcome.
					(void)NLS::Core::GetFileSystem().Delete(m_lockPath.string(), /*recurse=*/true);
						if (diagnostics != nullptr)
						{
							*diagnostics += "Removed stale shader artifact lock: " + m_lockPath.string();
							if (!staleOwner.empty())
								*diagnostics += " owner={" + staleOwner + "}";
							*diagnostics += "\n";
						}
						continue;
					}

					if (std::chrono::steady_clock::now() >= deadline)
						break;

					std::this_thread::sleep_for(std::chrono::milliseconds(m_options.retryIntervalMilliseconds));
				}
				while (m_options.timeoutMilliseconds != 0u || std::chrono::steady_clock::now() < deadline);

				if (diagnostics != nullptr)
				{
					*diagnostics += "timed out waiting for shader artifact lock: " + m_lockPath.string();
					const std::string currentOwner = ReadShaderArtifactLockOwner(m_lockPath);
					if (!currentOwner.empty())
						*diagnostics += " owner={" + currentOwner + "}";
					if (!m_options.owner.empty())
						*diagnostics += " waiter=" + m_options.owner;
					*diagnostics += "\n";
				}
			}

			~ShaderArtifactLock()
			{
				if (!m_acquired)
					return;

				std::error_code error;
				(void)NLS::Core::GetFileSystem().Delete(m_lockPath.string(), /*recurse=*/true);;
			}

			bool IsAcquired() const
			{
				return m_acquired;
			}

		private:
			std::filesystem::path m_lockPath;
			ShaderArtifactLockOptions m_options;
			bool m_acquired = false;
		};

		bool CommitShaderArtifactBytesAtomic(
			const ShaderArtifactStagingPlan& plan,
			const std::vector<uint8_t>& content,
			const ShaderArtifactLockOptions& lockOptions,
			std::string* diagnostics)
		{
			const std::filesystem::path finalPath(plan.finalPath);
			const auto temporaryPath = ShaderFileSystemPath(plan.temporaryPath);
			const auto lockPath = ShaderFileSystemPath(plan.lockPath);

			// As above: the directory failure is reported before the lock is taken, so a lock failure
			// is never mistaken for a missing directory and vice versa.
			{
				std::string directoryDiagnostics;
				if (!NLS::Core::GetFileSystem().CreatePath(finalPath.parent_path().string(),
						&directoryDiagnostics))
				{
					if (diagnostics != nullptr)
						*diagnostics = "Shader artifact directory could not be created: " +
							finalPath.parent_path().string() + " (" + directoryDiagnostics + ")";
					return {};
				}
			}

			std::error_code error;

			ShaderArtifactLock lock(lockPath, lockOptions, diagnostics);
			if (!lock.IsAcquired())
			{
				if (diagnostics != nullptr)
					*diagnostics += "Failed to acquire shader artifact lock: " + lockPath.string() + "\n";
				return false;
			}

			// Pre-write cleanup; its result was never read -- the write below reports any problem.
			(void)NLS::Core::GetFileSystem().Delete(temporaryPath.string(), /*recurse=*/false);
			if (!WriteBinaryFile(temporaryPath, content))
			{
				if (diagnostics != nullptr)
					*diagnostics += "Failed to write temporary shader artifact: " + temporaryPath.string() + "\n";
				(void)NLS::Core::GetFileSystem().Delete(temporaryPath.string(), /*recurse=*/false);
				return false;
			}

			const bool committed = TryCommitStagedShaderArtifact(temporaryPath, finalPath, diagnostics);
			if (!committed)
				(void)NLS::Core::GetFileSystem().Delete(temporaryPath.string(), /*recurse=*/false);
			return committed;
		}

		std::string BuildToolchainVersionFingerprint(const std::filesystem::path& executable)
		{
			std::error_code error;
			const auto fileSize = std::filesystem::file_size(executable, error);
			const auto writeTime = std::filesystem::last_write_time(executable, error);

			std::ostringstream stream;
			stream << "size=" << (error ? 0u : fileSize);
			stream << ";mtime=";
			if (!error)
			{
				const auto writeTimeNanoseconds =
					std::chrono::duration_cast<std::chrono::nanoseconds>(writeTime.time_since_epoch()).count();
				stream << static_cast<std::int64_t>(writeTimeNanoseconds);
			}
			else
				stream << 0;
			return stream.str();
		}

		ShaderCompilerToolchainIdentity BuildDxcToolchainIdentity(const std::filesystem::path& dxcPath)
		{
			ShaderCompilerToolchainIdentity identity;
			std::error_code error;
			identity.compilerPath = std::filesystem::weakly_canonical(dxcPath, error).string();
			if (identity.compilerPath.empty())
				identity.compilerPath = dxcPath.string();
			identity.compilerVersion = BuildToolchainVersionFingerprint(dxcPath);
			identity.argumentSchemaVersion = kDxcArgumentSchemaVersion;
			return identity;
		}

		std::string StageToProfilePrefix(ShaderCompilationStage stage)
		{
			switch (stage)
			{
			case ShaderCompilationStage::Vertex: return "vs";
			case ShaderCompilationStage::Pixel: return "ps";
			case ShaderCompilationStage::Compute: return "cs";
			default: return "unknown";
			}
		}

		std::string StageToString(ShaderCompilationStage stage)
		{
			switch (stage)
			{
			case ShaderCompilationStage::Vertex: return "vertex";
			case ShaderCompilationStage::Pixel: return "pixel";
			case ShaderCompilationStage::Compute: return "compute";
			default: return "unknown";
			}
		}

		std::string TargetPlatformToString(ShaderTargetPlatform platform)
		{
			switch (platform)
			{
			case ShaderTargetPlatform::DXIL: return "dxil";
			case ShaderTargetPlatform::SPIRV: return "spirv";
			case ShaderTargetPlatform::GLSL: return "glsl";
			default: return "unknown";
			}
		}

		std::string ShaderProcessStatusToString(ShaderProcessStatus status)
		{
			switch (status)
			{
			case ShaderProcessStatus::Succeeded: return "succeeded";
			case ShaderProcessStatus::Failed: return "failed";
			case ShaderProcessStatus::FailedToStart: return "failed-to-start";
			case ShaderProcessStatus::TimedOut: return "timed-out";
			case ShaderProcessStatus::Cancelled: return "cancelled";
			default: return "unknown";
			}
		}

		std::mutex& GetShaderCacheDatabaseMutex(const std::string& path)
		{
			static std::mutex registryMutex;
			static NLS::Map<std::string, std::unique_ptr<std::mutex>, Base::AllocationCategory::Rendering> mutexByPath;

			std::lock_guard registryLock(registryMutex);
			auto& mutex = mutexByPath[path];
			if (!mutex)
				mutex = std::make_unique<std::mutex>();
			return *mutex;
		}

		bool IsUsableDxcExecutable(const std::filesystem::path& path, const bool probeNativeExecutable = true)
		{
			if (!NLS::Core::FilesystemQuery::Exists(path).value || NLS::Core::FilesystemQuery::IsDirectory(path).value)
				return false;

#if defined(_WIN32)
			return true;
#else
			std::string extension = path.extension().string();
			std::transform(
				extension.begin(),
				extension.end(),
				extension.begin(),
				[](const unsigned char ch)
				{
					return static_cast<char>(std::tolower(ch));
				});
			if (extension == ".exe")
				return false;

			if (access(path.string().c_str(), X_OK) != 0)
				return false;
			if (!probeNativeExecutable)
				return true;

			// Unix executable permission is not sufficient here: the repository
			// also carries a Linux DXC wrapper, which is visible and executable on
			// macOS but cannot load its ELF runtime. Probe the candidate through the
			// same process path used for compilation so incompatible binaries are
			// rejected during discovery and native toolchains can be skipped.
			ShaderProcessOptions probeOptions;
			probeOptions.timeoutMilliseconds = 2000u;
			const auto probe = ExecuteShaderCompilerProcess(path.string(), { "--version" }, probeOptions);
			return probe.status == ShaderProcessStatus::Succeeded;
#endif
		}

		std::string BuildMissingDxcDiagnostic()
		{
#if defined(_WIN32)
			return "Unable to locate dxc.exe. Add Tools/DXC/bin/x64/dxc.exe to the project, set DXC_PATH, or install the Windows 10 SDK.";
#else
			return "Unable to locate an executable native dxc. Add Tools/DXC/bin/dxc to the project, set DXC_PATH to a native dxc executable, or install a Vulkan SDK/DirectXShaderCompiler package for this platform.";
#endif
		}

		std::optional<std::filesystem::path> FindDxcExecutable()
		{
			const auto findBundledDxc = [](const std::filesystem::path& root) -> std::optional<std::filesystem::path>
			{
				// The unified third-party entry fetches DXC into ThirdParty/.cache and
				// leaves the source tree without it, so the cache layout has to be
				// searched before falling back to the platform SDK. Falling back first
				// is what silently selected the Windows SDK's older dxc and broke DXIL
				// validation, because an old compiler cannot validate a newer
				// container signature.
				const auto findInCacheRoot = [](const std::filesystem::path& cacheRoot)
					-> std::optional<std::filesystem::path>
				{
					if (!NLS::Core::FilesystemQuery::Exists(cacheRoot).value)
						return std::nullopt;
					std::vector<std::filesystem::path> versionDirectories;
					for (const auto& entry : std::filesystem::directory_iterator(cacheRoot))
					{
						if (entry.is_directory())
							versionDirectories.push_back(entry.path());
					}
					// Newest version wins, so a cache holding two fetched revisions
					// cannot pin the older one.
					std::sort(versionDirectories.begin(), versionDirectories.end(), std::greater<>());
					for (const auto& versionDirectory : versionDirectories)
					{
#if defined(_WIN32)
						const std::filesystem::path candidates[] =
						{
							versionDirectory / "src/bin/x64/dxc.exe",
							versionDirectory / "src/bin/arm64/dxc.exe",
							versionDirectory / "bin/x64/dxc.exe",
							versionDirectory / "bin/arm64/dxc.exe"
						};
#else
						const std::filesystem::path candidates[] =
						{
							versionDirectory / "src/bin/dxc",
							versionDirectory / "src/bin/x64/dxc",
							versionDirectory / "bin/dxc",
							versionDirectory / "bin/x64/dxc"
						};
#endif
						for (const auto& candidate : candidates)
						{
							if (IsUsableDxcExecutable(candidate))
								return candidate;
						}
					}
					return std::nullopt;
				};

				if (const auto cached = findInCacheRoot(root / "ThirdParty/.cache/dxc"))
					return cached;

				const std::filesystem::path directCandidates[] =
				{
#if defined(_WIN32)
					root / "Tools/DXC/bin/x64/dxc.exe",
					root / "Tools/DXC/bin/arm64/dxc.exe",
					root / "ThirdParty/DirectXShaderCompiler/bin/x64/dxc.exe"
#else
					root / "Tools/DXC/bin/dxc",
					root / "Tools/DXC/bin/x64/dxc",
					root / "Tools/DXC/bin/arm64/dxc",
					root / "ThirdParty/DirectXShaderCompiler/bin/dxc"
#endif
				};

				for (const auto& candidate : directCandidates)
				{
					if (IsUsableDxcExecutable(candidate))
						return candidate;
				}

				const auto versionedToolsRoot = root / "Tools/DXC";
				if (!NLS::Core::FilesystemQuery::Exists(versionedToolsRoot).value)
					return std::nullopt;

				std::vector<std::filesystem::path> versionDirectories;
				for (const auto& entry : std::filesystem::directory_iterator(versionedToolsRoot))
				{
					if (entry.is_directory())
						versionDirectories.push_back(entry.path());
				}

				std::sort(versionDirectories.begin(), versionDirectories.end(), std::greater<>());
				for (const auto& versionDirectory : versionDirectories)
				{
					const std::filesystem::path versionedCandidates[] =
					{
#if defined(_WIN32)
						versionDirectory / "bin/x64/dxc.exe",
						versionDirectory / "bin/arm64/dxc.exe"
#else
						versionDirectory / "bin/dxc",
						versionDirectory / "bin/x64/dxc",
						versionDirectory / "bin/arm64/dxc"
#endif
					};

					for (const auto& candidate : versionedCandidates)
					{
						if (IsUsableDxcExecutable(candidate))
							return candidate;
					}
				}

				return std::nullopt;
			};

			for (auto probe = std::filesystem::path(__FILE__).parent_path(); !probe.empty(); probe = probe.parent_path())
			{
				if (const auto bundledPath = findBundledDxc(probe); bundledPath.has_value())
					return bundledPath;

				if (probe == probe.parent_path())
					break;
			}

			for (auto probe = std::filesystem::current_path(); !probe.empty(); probe = probe.parent_path())
			{
				if (const auto bundledPath = findBundledDxc(probe); bundledPath.has_value())
					return bundledPath;

				if (probe == probe.parent_path())
					break;
			}

			if (const char* envPath = std::getenv("DXC_PATH"); envPath != nullptr && *envPath != '\0')
			{
				const std::filesystem::path path(envPath);
				if (IsUsableDxcExecutable(path, false))
					return path;
			}

			const auto findPathDxc = []() -> std::optional<std::filesystem::path>
			{
				const char* pathEnvironment = std::getenv("PATH");
				if (pathEnvironment == nullptr || *pathEnvironment == '\0')
					return std::nullopt;

#if defined(_WIN32)
				constexpr char pathSeparator = ';';
				const char* executableNames[] = {"dxc.exe", "dxc"};
#else
				constexpr char pathSeparator = ':';
				const char* executableNames[] = {"dxc"};
#endif

				const std::string pathList(pathEnvironment);
				std::size_t segmentBegin = 0u;
				while (segmentBegin <= pathList.size())
				{
					const std::size_t separator = pathList.find(pathSeparator, segmentBegin);
					const std::string segment = pathList.substr(
						segmentBegin,
						separator == std::string::npos ? std::string::npos : separator - segmentBegin);
					const std::filesystem::path directory = segment.empty() ? std::filesystem::path(".") : std::filesystem::path(segment);

					for (const char* executableName : executableNames)
					{
						const auto candidate = directory / executableName;
						if (IsUsableDxcExecutable(candidate))
							return candidate;
					}

					if (separator == std::string::npos)
						break;
					segmentBegin = separator + 1u;
				}

				return std::nullopt;
			};

			if (const auto pathDxc = findPathDxc(); pathDxc.has_value())
				return pathDxc;

#if !defined(_WIN32)
			const std::filesystem::path systemCandidates[] =
			{
				"/usr/local/bin/dxc",
				"/opt/homebrew/bin/dxc"
			};
			for (const auto& candidate : systemCandidates)
			{
				if (IsUsableDxcExecutable(candidate))
					return candidate;
			}
#endif

			const auto findSdkDxc = [](const std::filesystem::path& sdkRoot) -> std::optional<std::filesystem::path>
			{
				const std::filesystem::path candidates[] =
				{
#if defined(_WIN32)
					sdkRoot / "Bin/dxc.exe",
					sdkRoot / "Bin/x64/dxc.exe"
#else
					sdkRoot / "bin/dxc",
					sdkRoot / "Bin/dxc"
#endif
				};

				for (const auto& candidate : candidates)
				{
					if (IsUsableDxcExecutable(candidate))
						return candidate;
				}

				return std::nullopt;
			};

			if (const char* envPath = std::getenv("VULKAN_SDK"); envPath != nullptr && *envPath != '\0')
			{
				if (const auto sdkDxc = findSdkDxc(std::filesystem::path(envPath)); sdkDxc.has_value())
					return sdkDxc;
			}

			if (const char* envPath = std::getenv("VK_SDK_PATH"); envPath != nullptr && *envPath != '\0')
			{
				if (const auto sdkDxc = findSdkDxc(std::filesystem::path(envPath)); sdkDxc.has_value())
					return sdkDxc;
			}

#if defined(_WIN32)
			const char* programFilesX86 = std::getenv("ProgramFiles(x86)");
			if (programFilesX86 != nullptr)
			{
				const std::filesystem::path root(programFilesX86);
				const std::filesystem::path candidates[] =
				{
					root / "Windows Kits/10/Redist/D3D/x64/dxc.exe",
					root / "Windows Kits/10/bin/10.0.22621.0/x64/dxc.exe",
					root / "Windows Kits/10/bin/x64/dxc.exe",
					root / "Windows Kits/10/bin/10.0.22621.0/x86/dxc.exe",
					root / "Windows Kits/10/bin/x86/dxc.exe"
				};

				for (const auto& candidate : candidates)
				{
					if (NLS::Core::FilesystemQuery::Exists(candidate).value)
						return candidate;
				}
			}
#endif

			return std::nullopt;
		}

		std::filesystem::path GetShaderCacheDirectory()
		{
			// The renderer launches dxc as a child process. A directory that the
			// engine facade can create is not necessarily writable by that child
			// (sandboxed test hosts are one example), so probe with the same native
			// file API before selecting it.
			const auto canWrite = [](const std::filesystem::path& directory)
			{
				std::error_code error;
				std::filesystem::create_directories(directory, error);
				if (error || !std::filesystem::is_directory(directory, error) || error)
					return false;
				const auto probe = directory / (".write-probe-" + std::to_string(
					std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp");
				std::ofstream output(probe, std::ios::binary | std::ios::trunc);
				if (!output)
					return false;
				output << '1';
				output.close();
				std::filesystem::remove(probe, error);
				return !error;
			};

			std::vector<std::filesystem::path> candidates;
			if (const char* overridePath = std::getenv("NLS_SHADER_CACHE_DIRECTORY");
				overridePath != nullptr && *overridePath != '\0')
				candidates.emplace_back(overridePath);
			if (const std::string persistent = NLS::Platform::GetPersistentDataPath(); !persistent.empty())
				candidates.emplace_back(std::filesystem::path(persistent) / "Nullus" / "ShaderCache");

			// Keep a project-local fallback for hosts where child processes cannot
			// access the user's persistent directory. Normal installations still
			// use the persistent path above.
			candidates.push_back(std::filesystem::current_path() / "build" / "tmp" / "NullusShaderCache");
			candidates.push_back(std::filesystem::temp_directory_path() / "NullusShaderCache");
			for (const auto& candidate : candidates)
				if (canWrite(candidate))
					return candidate;

			// Preserve the old final fallback and let the compile path report the
			// detailed write failure if every candidate is unavailable.
			return candidates.back();
		}

        bool TryGetShaderArtifactDirectory(
            const ShaderCompileOptions& options,
            std::filesystem::path& directory,
            std::string& diagnostics)
        {
            if (options.artifactDirectory.empty())
            {
                directory = GetShaderCacheDirectory();
                return true;
            }

            directory = std::filesystem::path(options.artifactDirectory);
            std::string reason;
            const bool created = NLS::Core::GetFileSystem().CreatePath(directory.string(), &reason);
            // Parallel stages may finish creating the same cache between filesystem checks.
            std::error_code error;
            if (std::filesystem::is_directory(directory, error))
                return true;

            diagnostics += created ? "Shader artifact path is not a directory: " : "Failed to create shader artifact directory: ";
            diagnostics += directory.string();
            if (!reason.empty())
                diagnostics += " (" + reason + ")";
            else if (error)
                diagnostics += " (" + error.message() + ")";
            return false;
        }

			bool ResolveSourceDependencies(
			const std::filesystem::path& filePath,
			const std::vector<std::string>& includeDirectories,
			std::set<std::filesystem::path>& visited,
			std::vector<std::string>& dependencies,
			std::string& hashInput,
			std::string& diagnostics)
		{
			const auto absolutePath = std::filesystem::weakly_canonical(filePath);
			if (!visited.insert(absolutePath).second)
				return true;

			const auto source = ReadTextFile(absolutePath);
			if (source.empty())
			{
				diagnostics += "Failed to read shader source: " + absolutePath.string() + "\n";
				return false;
			}

			dependencies.push_back(absolutePath.string());
			hashInput += absolutePath.string();
			hashInput += '\n';
			hashInput += source;
			hashInput += '\n';

            bool complete = true;
            std::istringstream stream(source);
            std::string line;
            while (std::getline(stream, line))
            {
                const auto include = ParseShaderIncludeDirective(line);
                if (!include)
                    continue;
                if (include->empty())
                {
                    complete = false;
                    continue;
                }
                const std::string includeName(*include);
                std::optional<std::filesystem::path> resolvedInclude;

                const auto localCandidate = absolutePath.parent_path() / includeName;
				if (NLS::Core::FilesystemQuery::Exists(localCandidate).value)
					resolvedInclude = localCandidate;

				if (!resolvedInclude.has_value())
                {
					for (const auto& includeDirectory : includeDirectories)
					{
						const auto candidate = std::filesystem::path(includeDirectory) / includeName;
						if (NLS::Core::FilesystemQuery::Exists(candidate).value)
						{
							resolvedInclude = candidate;
							break;
						}
					}
				}

				if (!resolvedInclude.has_value())
				{
                    complete = false;
                    diagnostics += "Failed to resolve include '" + includeName + "' from '" + absolutePath.string() + "'.\n";
                    continue;
                }

                if (!ResolveSourceDependencies(*resolvedInclude, includeDirectories, visited, dependencies, hashInput, diagnostics))
                    complete = false;
            }

            return complete;
        }

		UniformType ParseUniformType(const std::string& typeToken)
		{
			static constexpr std::array<std::string_view, 4> qualifiers = {
				"column_major", "row_major", "const", "static"
			};
			static constexpr std::array<std::pair<std::string_view, UniformType>, 8> types = {{
				{ "bool", UniformType::UNIFORM_BOOL },
				{ "int", UniformType::UNIFORM_INT },
				{ "uint", UniformType::UNIFORM_INT },
				{ "float", UniformType::UNIFORM_FLOAT },
				{ "float2", UniformType::UNIFORM_FLOAT_VEC2 },
				{ "float3", UniformType::UNIFORM_FLOAT_VEC3 },
				{ "float4", UniformType::UNIFORM_FLOAT_VEC4 },
				{ "float4x4", UniformType::UNIFORM_FLOAT_MAT4 }
			}};

			std::string_view remaining = typeToken;
			std::string_view type;
			while (!remaining.empty())
			{
				const auto begin = remaining.find_first_not_of(" \t\r\n");
				if (begin == std::string_view::npos)
					break;
				remaining.remove_prefix(begin);
				const auto end = remaining.find_first_of(" \t\r\n");
				const auto word = remaining.substr(0, end);
				remaining = end == std::string_view::npos ? std::string_view{} : remaining.substr(end);
				if (std::find(qualifiers.begin(), qualifiers.end(), word) != qualifiers.end())
					continue;
				if (!type.empty())
					return UniformType::UNIFORM_FLOAT;
				type = word;
			}

			for (const auto& [name, uniformType] : types)
				if (type == name)
					return uniformType;
			return UniformType::UNIFORM_FLOAT;
		}

		uint32_t GetUniformTypeSize(UniformType type)
		{
			switch (type)
			{
			case UniformType::UNIFORM_BOOL:
			case UniformType::UNIFORM_INT:
			case UniformType::UNIFORM_FLOAT:
				return 4;
			case UniformType::UNIFORM_FLOAT_VEC2:
				return 8;
			case UniformType::UNIFORM_FLOAT_VEC3:
				return 12;
			case UniformType::UNIFORM_FLOAT_VEC4:
				return 16;
			case UniformType::UNIFORM_FLOAT_MAT4:
				return 64;
			case UniformType::UNIFORM_SAMPLER_2D:
			case UniformType::UNIFORM_SAMPLER_CUBE:
			default:
				return 0;
			}
		}

		struct BindingInfo
		{
			uint32_t index = 0;
			uint32_t space = 0;
		};

		struct ResourceBindInfo
		{
			uint32_t byteSize = 0u;
		};

		std::optional<BindingInfo> ParseHlslBinding(const std::string& token)
		{
			static const std::regex bindingRegex(R"(([a-z]+)(\d+)(?:,space(\d+))?)", std::regex::icase);
			std::smatch match;
			if (!std::regex_match(token, match, bindingRegex))
				return std::nullopt;

			BindingInfo binding;
			binding.index = static_cast<uint32_t>(std::stoul(match[2].str()));
			binding.space = match[3].matched ? static_cast<uint32_t>(std::stoul(match[3].str())) : 0u;
			return binding;
		}

		ShaderResourceKind ParseResourceKind(const std::string& typeToken)
		{
			if (typeToken == "cbuffer")
				return ShaderResourceKind::UniformBuffer;
			if (typeToken == "sampler")
				return ShaderResourceKind::Sampler;
			if (typeToken == "texture")
				return ShaderResourceKind::SampledTexture;
			if (typeToken.find("StructuredBuffer") != std::string::npos)
				return ShaderResourceKind::StructuredBuffer;
			if (typeToken.rfind("RW", 0) == 0)
				return ShaderResourceKind::StorageBuffer;
			return ShaderResourceKind::Value;
		}

		UniformType ParseResourceUniformType(const std::string& typeToken, const std::string& dimToken)
		{
			if (typeToken == "texture")
			{
				if (dimToken == "cube")
					return UniformType::UNIFORM_SAMPLER_CUBE;
				return UniformType::UNIFORM_SAMPLER_2D;
			}

			return UniformType::UNIFORM_INT;
		}

		ShaderResourceKind ParseDxcResourceKind(
			const std::string& typeToken,
			const std::string& formatToken,
			const std::string& dimToken)
		{
			if (typeToken == "cbuffer")
				return ShaderResourceKind::UniformBuffer;
			if (typeToken == "sampler")
				return ShaderResourceKind::Sampler;
			if (typeToken == "texture" && formatToken == "struct")
				return ShaderResourceKind::StructuredBuffer;
			if (typeToken == "UAV" && formatToken == "struct")
				return ShaderResourceKind::StorageBuffer;
            if ((typeToken == "UAV" || typeToken.rfind("RWTexture", 0) == 0) && dimToken != "buf" && dimToken != "r/w")
                return ShaderResourceKind::StorageTexture;
			if (typeToken == "texture")
				return ShaderResourceKind::SampledTexture;
			if (typeToken.find("StructuredBuffer") != std::string::npos)
				return ShaderResourceKind::StructuredBuffer;
			if (typeToken.rfind("RW", 0) == 0 || typeToken == "UAV")
				return ShaderResourceKind::StorageBuffer;
			return ShaderResourceKind::Value;
		}

		ShaderReflection ParseReflectionDump(const std::string& dumpText, ShaderCompilationStage stage)
		{
			ShaderReflection reflection;
			std::unordered_map<std::string, size_t> constantBufferIndexByName;

			enum class Section
			{
				None,
				BufferDefinitions,
				ResourceBindings
			};

			Section section = Section::None;
			ShaderConstantBufferDesc* currentBuffer = nullptr;
			std::string currentResourceBindInfoName;
			std::unordered_map<std::string, ResourceBindInfo> resourceBindInfoByName;

			static const std::regex memberRegex(R"(^(.+?)\s+([A-Za-z_][A-Za-z0-9_]*)(?:\[(\d+)\])?;\s*;\s*Offset:\s*(\d+))");
			static const std::regex bufferSizeRegex(R"(^\}\s*([A-Za-z_][A-Za-z0-9_]*)\s*;\s*;\s*Offset:\s*\d+\s+Size:\s*(\d+))");
			static const std::regex resourceBindInfoRegex(R"(^Resource bind info for\s+([A-Za-z_][A-Za-z0-9_]*))");
			static const std::regex resourceBindInfoSizeRegex(R"(;\s*Offset:\s*\d+\s+Size:\s*(\d+))");

			std::istringstream stream(dumpText);
			std::string rawLine;
			while (std::getline(stream, rawLine))
			{
				const auto line = StripCommentPrefix(rawLine);
				if (line.empty())
					continue;

				std::smatch resourceInfoMatch;
					if (line.rfind("Resource bind info for", 0u) == 0u &&
						std::regex_search(line, resourceInfoMatch, resourceBindInfoRegex))
				{
					currentResourceBindInfoName = resourceInfoMatch[1].str();
					section = Section::None;
					currentBuffer = nullptr;
					continue;
				}

				if (!currentResourceBindInfoName.empty())
				{
					std::smatch sizeMatch;
					if (std::regex_search(line, sizeMatch, resourceBindInfoSizeRegex))
					{
						resourceBindInfoByName[currentResourceBindInfoName].byteSize =
							static_cast<uint32_t>(std::stoul(sizeMatch[1].str()));
						continue;
					}

					if (line == "}")
					{
						currentResourceBindInfoName.clear();
						continue;
					}
				}

				if (line == "Buffer Definitions:")
				{
					section = Section::BufferDefinitions;
					currentBuffer = nullptr;
					currentResourceBindInfoName.clear();
					continue;
				}

				if (line == "Resource Bindings:")
				{
					section = Section::ResourceBindings;
					currentBuffer = nullptr;
					currentResourceBindInfoName.clear();
					continue;
				}

				if (section == Section::BufferDefinitions)
				{
					if (line.rfind("cbuffer ", 0) == 0)
					{
						ShaderConstantBufferDesc buffer;
						buffer.name = Trim(line.substr(std::string("cbuffer ").size()));
						buffer.stage = stage;
						buffer.stageMask = ToShaderStageMask(stage);
						reflection.constantBuffers.push_back(buffer);
						constantBufferIndexByName[buffer.name] = reflection.constantBuffers.size() - 1;
						currentBuffer = &reflection.constantBuffers.back();
						continue;
					}

					if (currentBuffer == nullptr)
						continue;

					std::smatch match;
					if (std::regex_search(line, match, memberRegex))
					{
						ShaderCBufferMemberDesc member;
						member.type = ParseUniformType(match[1].str());
						member.name = match[2].str();
						if (member.name == currentBuffer->name)
							continue;
						member.arraySize = match[3].matched ? static_cast<uint32_t>(std::stoul(match[3].str())) : 1u;
						member.byteOffset = static_cast<uint32_t>(std::stoul(match[4].str()));
						member.byteSize = GetUniformTypeSize(member.type) * member.arraySize;
						currentBuffer->members.push_back(member);
						continue;
					}

					if (std::regex_search(line, match, bufferSizeRegex))
					{
						currentBuffer->byteSize = static_cast<uint32_t>(std::stoul(match[2].str()));
						currentBuffer = nullptr;
						continue;
					}
				}
				else if (section == Section::ResourceBindings)
				{
					if (line.rfind("---", 0) == 0 || line.rfind("Name", 0) == 0)
						continue;

						// DXC includes the shader IR after this table. Tokenizing a line is
						// linear even when that IR contains a very long non-binding line.
						std::istringstream columns(line);
						std::string resourceName, typeToken, formatToken, dimToken, idToken, bindToken, countToken, extra;
						if (!(columns >> resourceName >> typeToken >> formatToken >> dimToken >> idToken >> bindToken >> countToken) ||
							(columns >> extra))
						continue;

					const auto binding = ParseHlslBinding(bindToken);
					if (!binding.has_value())
						continue;
						uint32_t arraySize = 0u;
						const auto [countEnd, countError] = std::from_chars(
							countToken.data(), countToken.data() + countToken.size(), arraySize);
						if (countError != std::errc{} || countEnd != countToken.data() + countToken.size() ||
							arraySize > static_cast<uint32_t>((std::numeric_limits<int32_t>::max)()))
							continue;

					if (typeToken == "cbuffer")
					{
						const auto found = constantBufferIndexByName.find(resourceName);
						if (found != constantBufferIndexByName.end())
						{
							auto& buffer = reflection.constantBuffers[found->second];
							buffer.bindingIndex = binding->index;
							buffer.bindingSpace = binding->space;
						}
						continue;
					}

					ShaderPropertyDesc property;
					property.name = resourceName;
					property.kind = ParseDxcResourceKind(typeToken, formatToken, dimToken);
					property.type = ParseResourceUniformType(typeToken, dimToken);
                    if (dimToken == "3d") property.textureDimension = TextureDimension::Texture3D;
                    else if (dimToken == "cube") property.textureDimension = TextureDimension::TextureCube;
                    else if (dimToken == "2darray") property.textureDimension = TextureDimension::Texture2DArray;
					property.stage = stage;
					property.stageMask = ToShaderStageMask(stage);
					property.bindingIndex = binding->index;
					property.bindingSpace = binding->space;
						property.arraySize = static_cast<int32_t>(arraySize);
					if (const auto info = resourceBindInfoByName.find(resourceName); info != resourceBindInfoByName.end())
						property.byteSize = info->second.byteSize;
					reflection.properties.push_back(property);
				}
			}

		for (auto& buffer : reflection.constantBuffers)
		{
			if (buffer.byteSize == 0 && !buffer.members.empty())
			{
				uint32_t computedSize = 0;
				for (const auto& member : buffer.members)
				{
					const auto memberEnd = member.byteOffset + member.byteSize;
					if (memberEnd > computedSize)
						computedSize = memberEnd;
				}

				constexpr uint32_t kCBufferAlignment = 16u;
				buffer.byteSize = (computedSize + (kCBufferAlignment - 1u)) & ~(kCBufferAlignment - 1u);
			}

			for (const auto& member : buffer.members)
			{
				ShaderPropertyDesc property;
					property.name = member.name;
					property.type = member.type;
					property.kind = ShaderResourceKind::Value;
					property.stage = buffer.stage;
					property.stageMask = buffer.stageMask;
					property.bindingSpace = buffer.bindingSpace;
					property.bindingIndex = buffer.bindingIndex;
					property.arraySize = static_cast<int32_t>(member.arraySize);
					property.byteOffset = member.byteOffset;
					property.byteSize = member.byteSize;
					property.parentConstantBuffer = buffer.name;
					reflection.properties.push_back(property);
				}
			}

			return reflection;
		}

		class NullShaderCompilerBackend final : public IShaderCompilerBackend
		{
		public:
			ShaderCompilationOutput Compile(const ShaderCompilationInput& input) override
			{
				ShaderCompilationOutput output;
				output.status = ShaderCompilationStatus::Failed;

				std::ostringstream stream;
				stream << "Shader compilation backend is not configured. "
					<< "Asset='" << input.assetPath << "', Stage=" << static_cast<int>(input.stage)
					<< ", EntryPoint='" << input.options.entryPoint << "'.";
				output.diagnostics = stream.str();
				return output;
			}

			ShaderReflection Reflect(const ShaderCompilationInput&) override
			{
				return {};
			}

			ShaderReflection Reflect(const ShaderCompilationInput&, const ShaderCompilationOutput&) override
			{
				return {};
			}

			const char* GetBackendName() const override
			{
				return "NullShaderCompilerBackend";
			}
		};

		class DxcShaderCompilerBackend final : public IShaderCompilerBackend
		{
		public:
			ShaderCompilationOutput Compile(const ShaderCompilationInput& input) override
			{
				ShaderCompilationOutput output;
				output.dependencyPaths.clear();

				const auto dxcPath = FindDxcExecutable();
				if (!dxcPath.has_value())
				{
					output.status = ShaderCompilationStatus::Failed;
					output.diagnostics = BuildMissingDxcDiagnostic();
					return output;
				}

				const std::filesystem::path sourcePath = std::filesystem::weakly_canonical(std::filesystem::path(input.assetPath));
				if (!NLS::Core::FilesystemQuery::Exists(sourcePath).value)
				{
					output.status = ShaderCompilationStatus::Failed;
					output.diagnostics = "Shader source file does not exist: " + sourcePath.string();
					return output;
				}

				std::vector<std::string> includeDirectories = input.options.includeDirectories;
				includeDirectories.push_back(sourcePath.parent_path().string());

				std::set<std::filesystem::path> visited;
				std::string hashInput;
				std::string dependencyDiagnostics;
				ResolveSourceDependencies(sourcePath, includeDirectories, visited, output.dependencyPaths, hashInput, dependencyDiagnostics);

				output.cacheKey = BuildShaderCompilationCacheKey(
					input,
					hashInput,
					BuildDxcToolchainIdentity(*dxcPath));

				std::filesystem::path cacheDirectory;
				if (!TryGetShaderArtifactDirectory(input.options, cacheDirectory, output.diagnostics))
				{
					output.status = ShaderCompilationStatus::Failed;
					return output;
				}

				const auto baseName = sourcePath.stem().string() + "_" + StageToProfilePrefix(input.stage) + "_" + output.cacheKey;
				const auto artifactExtension = input.options.targetPlatform == ShaderTargetPlatform::SPIRV ? ".spv" : ".dxil";
				const auto artifactPath = cacheDirectory / (baseName + artifactExtension);
				const auto stagingPlan = BuildShaderArtifactStagingPlan(artifactPath.string(), "dxc");
					const auto stagingPath = ShaderFileSystemPath(stagingPlan.temporaryPath);
					const auto lockPath = ShaderFileSystemPath(stagingPlan.lockPath);
				output.artifactPath = artifactPath.string();
				{
					// dxc writes its -Fo output directly, so the directory has to exist before
					// the compiler is launched. TryCommitStagedShaderArtifact creates it later,
					// which is too late: a fresh project or a new cache key would fail with
					// "系统找不到指定的路径" and no diagnostic pointing at the real cause.
					// The create is a create, so "already exists" is a success on both sides; only a real failure is
					// reported, and the sentence now carries the facade's reason instead of the OS text.
					std::string directoryDiagnostics;
					if (!NLS::Core::GetFileSystem().CreatePath(stagingPath.parent_path().string(),
							&directoryDiagnostics))
					{
						output.status = ShaderCompilationStatus::Failed;
						output.diagnostics = "Shader artifact directory could not be created: " +
							std::filesystem::path(stagingPlan.temporaryPath).parent_path().string() +
							" (" + directoryDiagnostics + ")";
						return output;
					}
				}

					if (NLS::Core::FilesystemQuery::Exists(ShaderFileSystemPath(artifactPath)).value)
				{
					output.bytecode = ReadBinaryFile(artifactPath);
					output.status = output.bytecode.empty() ? ShaderCompilationStatus::Failed : ShaderCompilationStatus::Succeeded;
					if (output.status == ShaderCompilationStatus::Failed)
						output.diagnostics = "Cached shader artifact exists but could not be read: " + artifactPath.string();
					return output;
				}

				std::vector<std::string> arguments =
				{
					"-nologo",
					"-E", input.options.entryPoint,
					"-T", input.options.targetProfile,
						"-Fo", stagingPath.string()
				};

				if (input.options.enableDebugInfo)
					arguments.push_back("-Zi");
				if (input.options.treatWarningsAsErrors)
					arguments.push_back("-WX");
				if (input.options.targetPlatform == ShaderTargetPlatform::SPIRV)
				{
					arguments.push_back("-spirv");
					arguments.push_back("-fspv-reflect");
					arguments.push_back("-fspv-target-env=vulkan1.1");
						// Apply the same register shifts to implicit bindings such as
						// DXC's $Globals buffer, so reflection can recover HLSL slots.
						arguments.push_back("-fvk-auto-shift-bindings");
					arguments.push_back("-D");
					arguments.push_back("NLS_SPIRV=1");
					// DXC otherwise places b0/t0/s0/u0 at the same Vulkan
					// binding number. Descriptor bindings are a single namespace
					// in Vulkan, so keep the logical register spaces while giving
					// each HLSL register class a disjoint range.
					arguments.insert(arguments.end(), {
						"-fvk-b-shift", "8", "0",
						"-fvk-b-shift", "12", "1",
						"-fvk-b-shift", "16", "2",
						"-fvk-b-shift", "20", "3",
						"-fvk-t-shift", "0", "0",
						"-fvk-t-shift", "16", "1",
						"-fvk-t-shift", "32", "2",
						"-fvk-t-shift", "48", "3",
						"-fvk-s-shift", "0", "0",
						"-fvk-s-shift", "80", "1",
						"-fvk-s-shift", "96", "2",
						"-fvk-s-shift", "112", "3",
						"-fvk-u-shift", "128", "0",
						"-fvk-u-shift", "144", "1",
						"-fvk-u-shift", "160", "2",
						"-fvk-u-shift", "176", "3"
					});
					arguments.push_back("-fvk-use-dx-layout");
				}

				for (const auto& includeDirectory : includeDirectories)
				{
					arguments.push_back("-I");
					arguments.push_back(includeDirectory);
				}

				for (const auto& macro : input.options.macros)
				{
					arguments.push_back("-D");
					arguments.push_back(macro.name + "=" + macro.value);
				}

				arguments.push_back(sourcePath.string());

				const auto process = ExecuteShaderCompilerProcess(dxcPath->string(), arguments);
				output.diagnostics = dependencyDiagnostics + process.output;
				if (!process.diagnostics.empty())
					output.diagnostics += "\n" + process.diagnostics;

					if (process.status == ShaderProcessStatus::Succeeded && NLS::Core::FilesystemQuery::Exists(stagingPath).value)
				{
						ShaderArtifactLock lock(lockPath);
					if (!lock.IsAcquired())
					{
						output.status = ShaderCompilationStatus::Failed;
						output.diagnostics += "\n[artifact-lock-failed] " + stagingPlan.lockPath;
						return output;
					}

						if (!TryCommitStagedShaderArtifact(stagingPath, artifactPath, &output.diagnostics))
					{
						output.status = ShaderCompilationStatus::Failed;
						output.diagnostics += "\n[artifact-commit-failed] " + artifactPath.string();
						return output;
					}
				}

					if (process.status != ShaderProcessStatus::Succeeded || !NLS::Core::FilesystemQuery::Exists(ShaderFileSystemPath(artifactPath)).value)
				{
					output.status = ShaderCompilationStatus::Failed;
					if (process.status != ShaderProcessStatus::Succeeded)
					{
						output.diagnostics += "\n[process-status] " + ShaderProcessStatusToString(process.status);
						output.diagnostics += "\n[dxc-exit-code] " + std::to_string(process.exitCode);
					}
						if (!NLS::Core::FilesystemQuery::Exists(ShaderFileSystemPath(artifactPath)).value)
					{
						output.diagnostics += "\n[missing-artifact] " + artifactPath.string();
							if (NLS::Core::FilesystemQuery::Exists(stagingPath).value)
							output.diagnostics += "\n[staged-artifact] " + stagingPlan.temporaryPath;
					}
					output.diagnostics += "\n[dxc-command] " + process.commandLine;
					return output;
				}

				output.bytecode = ReadBinaryFile(artifactPath);
				output.status = output.bytecode.empty() ? ShaderCompilationStatus::Failed : ShaderCompilationStatus::Succeeded;
				if (output.status == ShaderCompilationStatus::Failed)
					output.diagnostics += "Compiled shader artifact was produced but could not be read.\n";

				return output;
			}

			ShaderReflection Reflect(const ShaderCompilationInput& input) override
			{
				auto compileOutput = Compile(input);
				return Reflect(input, compileOutput);
			}

			ShaderReflection Reflect(const ShaderCompilationInput& input, const ShaderCompilationOutput& compileOutput) override
			{
				if (compileOutput.status != ShaderCompilationStatus::Succeeded || compileOutput.artifactPath.empty())
					return {};

				const auto reflectionCachePath = std::filesystem::path(compileOutput.artifactPath).replace_extension(
					std::filesystem::path(compileOutput.artifactPath).extension().string() + ".reflect.txt");
					if (NLS::Core::FilesystemQuery::Exists(ShaderFileSystemPath(reflectionCachePath)).value)
				{
					const auto cachedDump = ReadTextFile(reflectionCachePath);
					if (!cachedDump.empty())
						return ParseReflectionDump(cachedDump, input.stage);
				}

				const auto dxcPath = FindDxcExecutable();
				if (!dxcPath.has_value())
					return {};

				const std::vector<std::string> arguments =
				{
					"-dumpbin",
						ShaderFileSystemPath(compileOutput.artifactPath).string()
				};
				const auto process = ExecuteShaderCompilerProcess(dxcPath->string(), arguments);
				if (process.status != ShaderProcessStatus::Succeeded)
					return {};
				if (!process.output.empty())
					WriteShaderArtifactTextAtomic(reflectionCachePath.string(), process.output);
				return ParseReflectionDump(process.output, input.stage);
			}

			const char* GetBackendName() const override
			{
				return "DxcShaderCompilerBackend";
			}
		};
	}

	std::string BuildShaderCompilationCacheKey(
		const ShaderCompilationInput& input,
		std::string_view sourceDependencyFingerprint,
		const ShaderCompilerToolchainIdentity& toolchain)
	{
		std::string hashInput;
		hashInput += sourceDependencyFingerprint;
		hashInput += '\n';
		hashInput += input.assetPath;
		hashInput += '\n';
		hashInput += input.options.entryPoint;
		hashInput += '\n';
		hashInput += input.options.targetProfile;
		hashInput += '\n';
		hashInput += TargetPlatformToString(input.options.targetPlatform);
		hashInput += '\n';
		hashInput += StageToString(input.stage);
		hashInput += '\n';
		hashInput += input.options.enableDebugInfo ? "debug" : "nodebug";
		hashInput += '\n';
		hashInput += input.options.treatWarningsAsErrors ? "werror" : "nowerror";
		hashInput += '\n';
		hashInput += toolchain.compilerPath;
		hashInput += '\n';
		hashInput += toolchain.compilerVersion;
		hashInput += '\n';
		hashInput += toolchain.argumentSchemaVersion;
		hashInput += '\n';

		for (const auto& includeDirectory : input.options.includeDirectories)
		{
			hashInput += "include=";
			hashInput += includeDirectory;
			hashInput += '\n';
		}

		for (const auto& macro : input.options.macros)
		{
			hashInput += "macro=";
			hashInput += macro.name;
			hashInput += '=';
			hashInput += macro.value;
			hashInput += '\n';
		}

		return ToHex(HashStringFNV1a(hashInput));
	}

	ShaderCompilerToolchainIdentity GetCurrentShaderCompilerToolchainIdentity()
	{
		auto dxcPath = FindDxcExecutable();
		if (dxcPath.has_value())
			return BuildDxcToolchainIdentity(*dxcPath);

		ShaderCompilerToolchainIdentity identity;
		identity.compilerPath = "unavailable";
		identity.compilerVersion = "unavailable";
		identity.argumentSchemaVersion = kDxcArgumentSchemaVersion;
		return identity;
	}

	std::string BuildShaderCompilerToolchainDependencyFingerprint()
	{
		const auto identity = GetCurrentShaderCompilerToolchainIdentity();
		std::string hashInput;
		hashInput += identity.compilerPath;
		hashInput += '\n';
		hashInput += identity.compilerVersion;
		hashInput += '\n';
		hashInput += identity.argumentSchemaVersion;
		hashInput += '\n';
		return ToHex(HashStringFNV1a(hashInput));
	}

		ShaderArtifactStagingPlan BuildShaderArtifactStagingPlan(std::string_view finalPath, std::string_view purpose)
		{
			ShaderArtifactStagingPlan plan;
			plan.finalPath = std::string(finalPath);

			const std::filesystem::path finalArtifactPath(plan.finalPath);
			const auto parentPath = finalArtifactPath.parent_path();
			const auto filename = finalArtifactPath.filename().string();
			const auto purposeSuffix = SanitizeArtifactPurpose(purpose);
			std::ostringstream uniqueInput;
			uniqueInput << plan.finalPath << "|" << purposeSuffix << "|"
				<< std::chrono::steady_clock::now().time_since_epoch().count() << "|"
				<< std::this_thread::get_id();
			const auto uniqueSuffix = ToHex(HashStringFNV1a(uniqueInput.str()));

			// The staging name only has to be unique per writer, not memorable: dxc opens it
			// through the legacy Win32 APIs, so every character here counts against MAX_PATH
			// (260) on top of a 64-character content-addressed directory. A 64-bit FNV-1a
			// hash is truncated to 8 hex digits -- collision odds are negligible next to the
			// timestamp and thread id already mixed in, and it keeps 8 more characters of
			// headroom for deep project roots.
			std::string shortSuffix = uniqueSuffix;
			if (shortSuffix.size() > 8u)
				shortSuffix.resize(8u);
			plan.temporaryPath = (parentPath / (filename + "." + purposeSuffix + "." + shortSuffix + ".tmp")).string();
			plan.lockPath = (parentPath / (filename + "." + purposeSuffix + ".lock")).string();
			return plan;
		}

	bool WriteShaderArtifactTextAtomic(std::string_view finalPath, std::string_view content, std::string* diagnostics)
	{
		const auto plan = BuildShaderArtifactStagingPlan(finalPath, "text");
		return CommitShaderArtifactBytesAtomic(
			plan,
			std::vector<uint8_t>(content.begin(), content.end()),
			ShaderArtifactLockOptions{},
			diagnostics);
	}

	bool WriteShaderArtifactTextAtomic(
		std::string_view finalPath,
		std::string_view content,
		const ShaderArtifactLockOptions& lockOptions,
		std::string* diagnostics)
	{
		const auto plan = BuildShaderArtifactStagingPlan(finalPath, "text");
		return CommitShaderArtifactBytesAtomic(
			plan,
			std::vector<uint8_t>(content.begin(), content.end()),
			lockOptions,
			diagnostics);
	}

	ShaderProcessResult ExecuteShaderCompilerProcess(
		std::string_view executable,
		const std::vector<std::string>& arguments,
		const ShaderProcessOptions& options)
	{
		ShaderProcessResult result;

		std::ostringstream commandLineBuilder;
		commandLineBuilder << QuoteCommandArgument(std::string(executable));
		for (const auto& argument : arguments)
			commandLineBuilder << ' ' << QuoteCommandArgument(argument);
		result.commandLine = commandLineBuilder.str();

		if (options.cancellationFlag != nullptr && options.cancellationFlag->load())
		{
			result.status = ShaderProcessStatus::Cancelled;
			result.diagnostics = "Shader compiler process cancelled before launch: " + result.commandLine;
			return result;
		}

#if defined(_WIN32)
		SECURITY_ATTRIBUTES securityAttributes{};
		securityAttributes.nLength = sizeof(securityAttributes);
		securityAttributes.bInheritHandle = TRUE;

		HANDLE readPipe = nullptr;
		HANDLE writePipe = nullptr;
		if (!CreatePipe(&readPipe, &writePipe, &securityAttributes, 0))
		{
			result.status = ShaderProcessStatus::FailedToStart;
			result.diagnostics = "Failed to create shader compiler process pipe for: " + result.commandLine;
			return result;
		}

		SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

		STARTUPINFOA startupInfo{};
		startupInfo.cb = sizeof(startupInfo);
		startupInfo.dwFlags = STARTF_USESTDHANDLES;
		startupInfo.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
		startupInfo.hStdOutput = writePipe;
		startupInfo.hStdError = writePipe;

		std::vector<char> mutableCommandLine(result.commandLine.begin(), result.commandLine.end());
		mutableCommandLine.push_back('\0');

		PROCESS_INFORMATION processInfo{};
		HANDLE jobObject = CreateJobObjectA(nullptr, nullptr);
		if (jobObject != nullptr)
		{
			JOBOBJECT_EXTENDED_LIMIT_INFORMATION jobInfo{};
			jobInfo.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
			SetInformationJobObject(
				jobObject,
				JobObjectExtendedLimitInformation,
				&jobInfo,
				sizeof(jobInfo));
		}

		const BOOL created = CreateProcessA(
			nullptr,
			mutableCommandLine.data(),
			nullptr,
			nullptr,
			TRUE,
			CREATE_NO_WINDOW | CREATE_SUSPENDED,
			nullptr,
			nullptr,
			&startupInfo,
			&processInfo);

		CloseHandle(writePipe);

		if (!created)
		{
			const auto errorCode = GetLastError();
			result.status = ShaderProcessStatus::FailedToStart;
			result.diagnostics = "Failed to spawn shader compiler process (" + std::to_string(errorCode) + "): " + result.commandLine;
			CloseHandle(readPipe);
			if (jobObject != nullptr)
				CloseHandle(jobObject);
			return result;
		}

		if (jobObject != nullptr && !AssignProcessToJobObject(jobObject, processInfo.hProcess))
		{
			const auto errorCode = GetLastError();
			TerminateProcess(processInfo.hProcess, static_cast<UINT>(-1));
			result.status = ShaderProcessStatus::FailedToStart;
			result.diagnostics = "Failed to assign shader compiler process to cleanup job (" +
				std::to_string(errorCode) + "): " + result.commandLine;
			WaitForSingleObject(processInfo.hProcess, 5000);
			CloseHandle(readPipe);
			CloseHandle(processInfo.hThread);
			CloseHandle(processInfo.hProcess);
			CloseHandle(jobObject);
			return result;
		}

		std::string processOutput;
		const HANDLE outputReadPipe = readPipe;
		readPipe = nullptr;
		std::thread outputReader([outputReadPipe, &processOutput]()
		{
                NLS_PROFILE_REGISTER_THREAD("Shader Compiler Output");
			char buffer[4096];
			DWORD bytesRead = 0;
			while (ReadFile(outputReadPipe, buffer, static_cast<DWORD>(sizeof(buffer) - 1), &bytesRead, nullptr) && bytesRead > 0)
			{
				buffer[bytesRead] = '\0';
				processOutput += buffer;
			}
			CloseHandle(outputReadPipe);
		});

		ResumeThread(processInfo.hThread);

		const auto timeout = std::chrono::milliseconds(options.timeoutMilliseconds);
		const auto startTime = std::chrono::steady_clock::now();
		bool running = true;
		while (running)
		{
			if (options.cancellationFlag != nullptr && options.cancellationFlag->load())
			{
				if (jobObject != nullptr)
					TerminateJobObject(jobObject, static_cast<UINT>(-1));
				else
					TerminateProcess(processInfo.hProcess, static_cast<UINT>(-1));
				result.status = ShaderProcessStatus::Cancelled;
				result.diagnostics = "Shader compiler process cancelled: " + result.commandLine;
				break;
			}

			if (options.timeoutMilliseconds != 0u && std::chrono::steady_clock::now() - startTime >= timeout)
			{
				if (jobObject != nullptr)
					TerminateJobObject(jobObject, static_cast<UINT>(-1));
				else
					TerminateProcess(processInfo.hProcess, static_cast<UINT>(-1));
				result.status = ShaderProcessStatus::TimedOut;
				result.diagnostics = "Shader compiler process timed out after " + std::to_string(options.timeoutMilliseconds) + " ms: " + result.commandLine;
				break;
			}

			const DWORD waitResult = WaitForSingleObject(
				processInfo.hProcess,
				options.timeoutMilliseconds == 0u ? 50u : 10u);
			if (waitResult == WAIT_OBJECT_0)
				running = false;
			else if (waitResult != WAIT_TIMEOUT)
			{
				if (jobObject != nullptr)
					TerminateJobObject(jobObject, static_cast<UINT>(-1));
				else
					TerminateProcess(processInfo.hProcess, static_cast<UINT>(-1));
				result.status = ShaderProcessStatus::Failed;
				result.diagnostics = "Shader compiler process wait failed: " + result.commandLine;
				running = false;
			}
		}

		if (WaitForSingleObject(processInfo.hProcess, 5000) != WAIT_OBJECT_0 && result.diagnostics.empty())
			result.diagnostics = "Shader compiler process cleanup wait timed out: " + result.commandLine;

		if (jobObject != nullptr &&
			(result.status == ShaderProcessStatus::TimedOut || result.status == ShaderProcessStatus::Cancelled))
		{
			TerminateJobObject(jobObject, static_cast<UINT>(-1));
		}

		if (outputReader.joinable())
			outputReader.join();
		result.output = std::move(processOutput);

		DWORD exitCode = static_cast<DWORD>(-1);
		GetExitCodeProcess(processInfo.hProcess, &exitCode);
		result.exitCode = static_cast<int>(exitCode);

		if (result.status != ShaderProcessStatus::TimedOut &&
			result.status != ShaderProcessStatus::Cancelled &&
			result.status != ShaderProcessStatus::FailedToStart &&
			result.diagnostics.empty())
		{
			result.status = exitCode == 0u ? ShaderProcessStatus::Succeeded : ShaderProcessStatus::Failed;
			if (result.status == ShaderProcessStatus::Failed)
				result.diagnostics = "Shader compiler process exited with code " + std::to_string(result.exitCode) + ": " + result.commandLine;
		}

		if (readPipe != nullptr)
			CloseHandle(readPipe);
		CloseHandle(processInfo.hThread);
		CloseHandle(processInfo.hProcess);
		if (jobObject != nullptr)
			CloseHandle(jobObject);
#else
		int outputPipe[2] = {-1, -1};
		if (pipe(outputPipe) != 0)
		{
			result.status = ShaderProcessStatus::FailedToStart;
			result.diagnostics = "Failed to create shader compiler process pipe for: " + result.commandLine +
				" (" + std::strerror(errno) + ")";
			return result;
		}

		std::vector<std::string> storedArgs;
		storedArgs.reserve(arguments.size() + 1u);
		storedArgs.push_back(std::string(executable));
		for (const auto& argument : arguments)
			storedArgs.push_back(argument);

		std::vector<char*> argv;
		argv.reserve(storedArgs.size() + 1u);
		for (auto& argument : storedArgs)
			argv.push_back(argument.data());
		argv.push_back(nullptr);
		char** argvData = argv.data();

		pid_t childPid = fork();
		if (childPid < 0)
		{
			result.status = ShaderProcessStatus::FailedToStart;
			result.diagnostics = "Failed to fork shader compiler process for: " + result.commandLine +
				" (" + std::strerror(errno) + ")";
			close(outputPipe[0]);
			close(outputPipe[1]);
			return result;
		}

		if (childPid == 0)
		{
			close(outputPipe[0]);
			setpgid(0, 0);
			dup2(outputPipe[1], STDOUT_FILENO);
			dup2(outputPipe[1], STDERR_FILENO);
			close(outputPipe[1]);

			execvp(argvData[0], argvData);
			const char message[] = "Failed to spawn shader compiler process\n";
			write(STDERR_FILENO, message, sizeof(message) - 1u);
			_exit(127);
		}

		close(outputPipe[1]);
		bool processGroupAvailable = true;
		if (setpgid(childPid, childPid) != 0 && errno != EACCES)
			processGroupAvailable = false;

		const int pipeFlags = fcntl(outputPipe[0], F_GETFL, 0);
		if (pipeFlags < 0 || fcntl(outputPipe[0], F_SETFL, pipeFlags | O_NONBLOCK) != 0)
		{
			const auto errorMessage = std::string(std::strerror(errno));
			if (processGroupAvailable)
				kill(-childPid, SIGKILL);
			kill(childPid, SIGKILL);
			const auto cleanupDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			while (std::chrono::steady_clock::now() < cleanupDeadline)
			{
				const pid_t cleanupWait = waitpid(childPid, nullptr, WNOHANG);
				if (cleanupWait == childPid || (cleanupWait < 0 && errno != EINTR))
					break;
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			close(outputPipe[0]);
			result.status = ShaderProcessStatus::FailedToStart;
			result.diagnostics = "Failed to configure shader compiler process pipe for: " +
				result.commandLine + " (" + errorMessage + ")";
			return result;
		}

		std::string processOutput;
		int waitStatus = 0;
		auto drainOutput = [&]()
		{
			char buffer[4096];
			for (;;)
			{
				const ssize_t bytesRead = read(outputPipe[0], buffer, sizeof(buffer));
				if (bytesRead > 0)
				{
					processOutput.append(buffer, static_cast<std::size_t>(bytesRead));
					continue;
				}
				if (bytesRead == 0)
					break;
				if (errno == EINTR)
					continue;
				if (errno == EAGAIN || errno == EWOULDBLOCK)
					break;
				break;
			}
		};
		auto requestTermination = [&]()
		{
			if (processGroupAvailable && kill(-childPid, SIGKILL) == 0)
				return;
			kill(childPid, SIGKILL);
		};
		auto waitForExit = [&](const std::chrono::milliseconds timeoutLimit)
		{
			const auto waitDeadline = std::chrono::steady_clock::now() + timeoutLimit;
			while (timeoutLimit.count() == 0 || std::chrono::steady_clock::now() < waitDeadline)
			{
				drainOutput();
				const pid_t waitResult = waitpid(childPid, &waitStatus, WNOHANG);
				if (waitResult == childPid)
					return true;
				if (waitResult < 0 && errno != EINTR)
					return true;
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return false;
		};

		const auto timeout = std::chrono::milliseconds(options.timeoutMilliseconds);
		const auto startTime = std::chrono::steady_clock::now();
		bool processExited = false;
		bool terminationRequested = false;

		while (!processExited)
		{
			drainOutput();

			const pid_t waitResult = waitpid(childPid, &waitStatus, WNOHANG);
			if (waitResult == childPid)
			{
				processExited = true;
				break;
			}
			if (waitResult < 0 && errno != EINTR)
			{
				result.status = ShaderProcessStatus::Failed;
				result.diagnostics = "Shader compiler process wait failed: " + result.commandLine +
					" (" + std::strerror(errno) + ")";
				break;
			}

			if (options.cancellationFlag != nullptr && options.cancellationFlag->load())
			{
				requestTermination();
				result.status = ShaderProcessStatus::Cancelled;
				result.diagnostics = "Shader compiler process cancelled: " + result.commandLine;
				terminationRequested = true;
				break;
			}

			if (options.timeoutMilliseconds != 0u && std::chrono::steady_clock::now() - startTime >= timeout)
			{
				requestTermination();
				result.status = ShaderProcessStatus::TimedOut;
				result.diagnostics = "Shader compiler process timed out after " + std::to_string(options.timeoutMilliseconds) + " ms: " + result.commandLine;
				terminationRequested = true;
				break;
			}

			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}

		if (!processExited)
		{
			processExited = waitForExit(std::chrono::seconds(5));
			if (!processExited && result.diagnostics.empty())
				result.diagnostics = "Shader compiler process cleanup wait timed out: " + result.commandLine;
		}

		if (terminationRequested)
			requestTermination();

		for (;;)
		{
			char buffer[4096];
			const ssize_t bytesRead = read(outputPipe[0], buffer, sizeof(buffer));
			if (bytesRead > 0)
			{
				processOutput.append(buffer, static_cast<std::size_t>(bytesRead));
				continue;
			}
			if (bytesRead < 0 && errno == EINTR)
				continue;
			if (bytesRead < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				const ssize_t retryBytesRead = read(outputPipe[0], buffer, sizeof(buffer));
				if (retryBytesRead > 0)
				{
					processOutput.append(buffer, static_cast<std::size_t>(retryBytesRead));
					continue;
				}
			}
			break;
		}
		close(outputPipe[0]);

		result.output = std::move(processOutput);
		if (WIFEXITED(waitStatus))
			result.exitCode = WEXITSTATUS(waitStatus);
		else if (WIFSIGNALED(waitStatus))
			result.exitCode = -WTERMSIG(waitStatus);
		else
			result.exitCode = -1;

		if (result.status != ShaderProcessStatus::TimedOut &&
			result.status != ShaderProcessStatus::Cancelled &&
			result.status != ShaderProcessStatus::FailedToStart &&
			result.diagnostics.empty())
		{
			result.status = WIFEXITED(waitStatus) && WEXITSTATUS(waitStatus) == 0
				? ShaderProcessStatus::Succeeded
				: ShaderProcessStatus::Failed;
			if (result.status == ShaderProcessStatus::Failed)
				result.diagnostics = "Shader compiler process exited with code " + std::to_string(result.exitCode) + ": " + result.commandLine;
		}
#endif

		return result;
	}

	ShaderCompiler::ShaderCompiler()
		: m_backend(std::make_unique<DxcShaderCompilerBackend>())
	{
	}

	ShaderCompiler::ShaderCompiler(std::unique_ptr<IShaderCompilerBackend> backend)
		: m_backend(backend ? std::move(backend) : std::make_unique<DxcShaderCompilerBackend>())
	{
	}

	void ShaderCompiler::SetBackend(std::unique_ptr<IShaderCompilerBackend> backend)
	{
		m_backend = backend ? std::move(backend) : std::make_unique<DxcShaderCompilerBackend>();
	}

	const IShaderCompilerBackend* ShaderCompiler::GetBackend() const
	{
		return m_backend.get();
	}

	ShaderCompilationOutput ShaderCompiler::Compile(const ShaderCompilationInput& input) const
	{
		const auto preparedInput = PrepareCompileInput(input);
		auto output = m_backend->Compile(preparedInput);
		PersistCacheRecord(preparedInput, output);
		return output;
	}

	ShaderCompilationInput ShaderCompiler::PrepareCompileInput(const ShaderCompilationInput& input) const
	{
		auto preparedInput = input;
		if (preparedInput.options.artifactDirectory.empty() && m_cacheDatabasePath.has_value())
		{
			const auto databaseDirectory = std::filesystem::path(*m_cacheDatabasePath).parent_path();
			preparedInput.options.artifactDirectory = databaseDirectory.empty()
				? std::filesystem::path(".").string()
				: databaseDirectory.string();
		}
		return preparedInput;
	}

	void ShaderCompiler::PersistCacheRecord(
		const ShaderCompilationInput& input,
		const ShaderCompilationOutput& output) const
	{
		PersistCacheRecords({ input }, { output });
	}

	void ShaderCompiler::PersistCacheRecords(
		const std::vector<ShaderCompilationInput>& inputs,
		const std::vector<ShaderCompilationOutput>& outputs) const
	{
		if (!m_cacheDatabasePath.has_value() || inputs.empty() || outputs.empty())
			return;

		std::lock_guard databaseLock(GetShaderCacheDatabaseMutex(*m_cacheDatabasePath));
		ShaderCacheDatabase database;
		if (NLS::Core::FilesystemQuery::Exists(*m_cacheDatabasePath).value && !database.Load(*m_cacheDatabasePath))
			database.Clear();

		const auto recordCount = (std::min)(inputs.size(), outputs.size());
		bool hasRecordsToPersist = false;
		for (size_t index = 0u; index < recordCount; ++index)
		{
			const auto& output = outputs[index];
			if (output.cacheKey.empty())
				continue;

			database.Upsert(inputs[index], output, output.cacheKey, m_backend->GetBackendName());
			hasRecordsToPersist = true;
		}

		if (hasRecordsToPersist)
			database.Save(*m_cacheDatabasePath);
	}

	void ShaderCompiler::SetCacheDatabasePath(std::string path)
	{
		if (path.empty())
			m_cacheDatabasePath.reset();
		else
			m_cacheDatabasePath = std::move(path);
	}

	const std::optional<std::string>& ShaderCompiler::GetCacheDatabasePath() const
	{
		return m_cacheDatabasePath;
	}

	std::vector<ShaderCompilationOutput> ShaderCompiler::CompileBatch(const std::vector<ShaderCompilationInput>& inputs) const
	{
		std::vector<ShaderCompilationOutput> outputs(inputs.size());
		if (inputs.empty())
			return outputs;

		std::vector<ShaderCompilationInput> preparedInputs;
		preparedInputs.reserve(inputs.size());
		for (const auto& input : inputs)
			preparedInputs.push_back(PrepareCompileInput(input));

		std::vector<std::future<ShaderCompilationOutput>> futures;
		futures.reserve(inputs.size());
		for (const auto& input : preparedInputs)
		{
			futures.push_back(std::async(
				std::launch::async,
                    [this, input, workerIndex = futures.size()]()
				{
                        NLS_PROFILE_REGISTER_THREAD("Shader Compile Worker " + std::to_string(workerIndex));
					return m_backend->Compile(input);
				}));
		}

		for (size_t index = 0u; index < futures.size(); ++index)
			outputs[index] = futures[index].get();
		PersistCacheRecords(preparedInputs, outputs);
		return outputs;
	}

	ShaderCompilationOutput ShaderCompiler::Compile(ShaderAsset& asset, const ShaderVariantKey& variantKey, const ShaderCompileOptions& options) const
	{
		ShaderCompilationInput input;
		input.assetPath = asset.GetSourcePath().empty() ? variantKey.assetPath : asset.GetSourcePath();
		input.stage = variantKey.stage;
		input.options = options;

		if (input.options.entryPoint.empty())
		{
			input.options.entryPoint = asset.GetEntryPoint(variantKey.stage);
		}

		if (input.options.targetProfile.empty())
		{
			input.options.targetProfile = asset.GetTargetProfile(variantKey.stage);
		}

		input.options.macros.insert(input.options.macros.end(), variantKey.macros.begin(), variantKey.macros.end());

		ShaderCompilationOutput output = Compile(input);
		asset.SetCompiledVariant(variantKey, output);
		return output;
	}

	ShaderReflection ShaderCompiler::Reflect(const ShaderCompilationInput& input) const
	{
		const auto preparedInput = PrepareCompileInput(input);
		return m_backend->Reflect(preparedInput);
	}

	ShaderReflection ShaderCompiler::Reflect(const ShaderCompilationInput& input, const ShaderCompilationOutput& compiledOutput) const
	{
		const auto preparedInput = PrepareCompileInput(input);
		return m_backend->Reflect(preparedInput, compiledOutput);
	}

	std::vector<ShaderReflection> ShaderCompiler::ReflectBatch(const std::vector<ShaderReflectionInput>& inputs) const
	{
		std::vector<ShaderReflection> reflections(inputs.size());
		if (inputs.empty())
			return reflections;

		std::vector<ShaderReflectionInput> preparedInputs;
		preparedInputs.reserve(inputs.size());
		for (const auto& input : inputs)
			preparedInputs.push_back({ PrepareCompileInput(input.input), input.compiledOutput });

		std::vector<std::future<ShaderReflection>> futures;
		futures.reserve(inputs.size());
		for (const auto& input : preparedInputs)
		{
			futures.push_back(std::async(
				std::launch::async,
                    [this, input, workerIndex = futures.size()]()
				{
                        NLS_PROFILE_REGISTER_THREAD("Shader Reflect Worker " + std::to_string(workerIndex));
					return m_backend->Reflect(input.input, input.compiledOutput);
				}));
		}

		for (size_t index = 0u; index < futures.size(); ++index)
			reflections[index] = futures[index].get();
		return reflections;
	}

    std::optional<std::string> ReadShaderSourceDependencyFingerprint(
        const std::string& path,
        std::vector<std::string> includeDirectories)
    {
        const auto source = std::filesystem::weakly_canonical(path);
        includeDirectories.push_back(source.parent_path().string());
        std::set<std::filesystem::path> visited;
        std::vector<std::string> dependencies;
        std::string hashInput;
        std::string diagnostics;
        if (!ResolveSourceDependencies(source, includeDirectories, visited, dependencies, hashInput, diagnostics) || !diagnostics.empty())
            return std::nullopt;
        return hashInput;
    }

    uint64_t HashShaderSourceDependencies(const std::string& path)
    {
        const std::filesystem::path source(path);
        std::set<std::filesystem::path> visited;
        std::vector<std::string> dependencies;
        std::string hashInput;
        std::string diagnostics;
        ResolveSourceDependencies(source, {source.parent_path().string()}, visited, dependencies, hashInput, diagnostics);
        return HashStringFNV1a(hashInput + diagnostics);
    }
}
