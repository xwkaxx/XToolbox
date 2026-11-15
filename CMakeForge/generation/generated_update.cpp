/**
 * @file generated_update.cpp
 * @brief 按生成基准保护开发者修改，全部预检后写入，并保存可恢复的事务记录。
 */
#include "generated_update.h"
#include "jsonc_merge.h"
#include "../../ThirdParty/nlohmann/json.hpp"
#include <Windows.h>
#include <algorithm>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <set>
#include <stdexcept>
#include <cstdint>
#include <cwctype>

namespace xtoolbox::cmakeforge
{
    std::filesystem::path GenerationCacheDirectory(const std::filesystem::path& root)
    {
        const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
        if (!size) throw std::runtime_error("LOCALAPPDATA is unavailable");
        std::wstring directory(size, L'\0');
        const DWORD written = GetEnvironmentVariableW(L"LOCALAPPDATA", directory.data(), size);
        if (!written || written >= size) throw std::runtime_error("Cannot locate local application data");
        directory.resize(written);
        const auto absolute = std::filesystem::absolute(root).lexically_normal().wstring();
        std::uint64_t hash = 14695981039346656037ull;
        for (const auto character : absolute)
        {
            const auto folded = static_cast<unsigned>(std::towlower(character));
            hash = (hash ^ (folded & 255u)) * 1099511628211ull;
            hash = (hash ^ (folded >> 8)) * 1099511628211ull;
        }
        std::ostringstream key;
        key << std::hex << hash;
        return std::filesystem::path(directory) / "XToolbox/CMakeForge/projects" / key.str();
    }

    namespace
    {
        namespace fs = std::filesystem;
        using Json = nlohmann::json;
        constexpr const char* StatePath = "@cache/generation-state.json";
        constexpr const char* JournalPath = "@cache/pending-update.json";
        constexpr const char* DeleteJournalPath = "@cache/pending-delete.json";
        constexpr const char* LegacyStatePath = ".cmakeforge/generation-state.json";
        bool Cached(const std::string& path) { return path.rfind("@cache/", 0) == 0; }
        fs::path Destination(const fs::path& root, const std::string& path)
        {
            return Cached(path) ? GenerationCacheDirectory(root) / fs::u8path(path.substr(7)) : root / fs::u8path(path);
        }
        const std::set<std::string> OutputPaths = {
            "CMakeLists.txt", "CMakePresets.json", "cmake/gcc-arm-none-eabi.cmake",
            "cmake/embedded/CMakeLists.txt", ".clangd", ".vscode/settings.json", ".vscode/launch.json",
            "cmake/user-before-project.cmake", "cmake/user-target.cmake"
        };
        std::set<std::string> DeletionPaths()
        {
            auto paths = OutputPaths;
            paths.insert(StatePath);
            paths.insert(LegacyStatePath);
            paths.insert("@cache/last-update.json");
            paths.insert(".cmakeforge/last-update.json");
            paths.insert(".cmakeforge/debug-info.txt");
            return paths;
        }

        void SafePath(const fs::path& root, const std::string& relative)
        {
            if (Cached(relative)) { SafePath(GenerationCacheDirectory(root), relative.substr(7)); return; }
            const auto suffix = fs::u8path(relative);
            if (suffix.is_absolute() || suffix.has_root_name()) throw std::runtime_error("Absolute output path rejected");
            for (const auto& part : suffix)
                if (part == ".." || part == ".") throw std::runtime_error("Output path traversal rejected");
            auto path = root;
            const auto check = [](const fs::path& entry)
            {
                const auto attributes = GetFileAttributesW(entry.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES)
                {
                    const auto code = GetLastError();
                    if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) return;
                    throw std::runtime_error("Cannot inspect path: " + entry.u8string());
                }
                if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
                    throw std::runtime_error("Linked output path rejected: " + entry.u8string());
            };
            // Check root ancestors too: an external junction must not redirect writes.
            auto ancestor = root;
            while (!ancestor.empty())
            {
                check(ancestor);
                const auto parent = ancestor.parent_path();
                if (parent == ancestor) break;
                ancestor = parent;
            }
            for (auto iterator = suffix.begin(); iterator != suffix.end(); ++iterator)
            {
                path /= *iterator;
                check(path);
                auto next = iterator;
                if (++next != suffix.end() && fs::exists(path) && !fs::is_directory(path))
                    throw std::runtime_error("Output parent is not a directory: " + path.u8string());
            }
        }

        std::string Read(const fs::path& root, const std::string& relative, bool& exists)
        {
            SafePath(root, relative);
            const auto path = Destination(root, relative);
            exists = fs::exists(path);
            if (!exists) return {};
            if (!fs::is_regular_file(path)) throw std::runtime_error("Expected regular file: " + relative);
            std::ifstream input(path, std::ios::binary);
            if (!input) throw std::runtime_error("Cannot read: " + relative);
            std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
            if (input.bad()) throw std::runtime_error("Read failed: " + relative);
            return text;
        }

        struct Handle
        {
            HANDLE value = INVALID_HANDLE_VALUE;
            ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
            Handle() = default;
            Handle(const Handle&) = delete;
            Handle& operator=(const Handle&) = delete;
        };

        void WriteNew(const fs::path& path, const std::string& content)
        {
            Handle handle;
            handle.value = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle.value == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot stage file: " + path.u8string());
            std::size_t offset = 0;
            while (offset < content.size())
            {
                DWORD written = 0;
                const auto count = static_cast<DWORD>((std::min)(content.size() - offset, std::size_t(1024 * 1024)));
                if (!WriteFile(handle.value, content.data() + offset, count, &written, nullptr) || written == 0)
                    throw std::runtime_error("Staging write failed: " + path.u8string());
                offset += written;
            }
            if (!FlushFileBuffers(handle.value)) throw std::runtime_error("Staging flush failed: " + path.u8string());
        }

        fs::path Stage(const fs::path& root, const std::string& content, const std::string& destination = JournalPath)
        {
            SafePath(root, destination);
            const auto directory = Destination(root, destination).parent_path();
            fs::create_directories(directory);
            // Stage on the destination volume so replacement remains an atomic rename.
            wchar_t buffer[MAX_PATH]{};
            if (!GetTempFileNameW(directory.c_str(), L"cfg", 0, buffer))
                throw std::runtime_error("Cannot reserve transaction staging file");
            const fs::path path(buffer);
            fs::remove(path);
            WriteNew(path, content);
            return path;
        }

        void Replace(const fs::path& root, const std::string& relative, const fs::path& staged)
        {
            SafePath(root, relative);
            const auto target = Destination(root, relative);
            fs::create_directories(target.parent_path());
            if (!MoveFileExW(staged.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("Cannot replace: " + relative + " (Windows " + std::to_string(GetLastError()) + ")");
        }

        std::string Normalize(std::string value)
        {
            if (value.compare(0, 3, "\xef\xbb\xbf") == 0) value.erase(0, 3);
            for (std::size_t pos = 0; (pos = value.find("\r\n", pos)) != std::string::npos;) value.erase(pos, 1);
            return value;
        }
        std::string MatchNewlines(std::string value, const std::string& current)
        {
            if (current.find("\r\n") != std::string::npos)
            {
                value = Normalize(value);
                for (std::size_t pos = 0; (pos = value.find('\n', pos)) != std::string::npos; pos += 2) value.insert(pos, 1, '\r');
            }
            return value;
        }
        struct Block { std::size_t begin, end; std::string content; };
        std::map<std::string, Block> Blocks(const std::string& text)
        {
            std::map<std::string, Block> blocks;
            std::string active;
            std::size_t begin = 0;
            for (std::size_t pos = 0; pos < text.size();)
            {
                auto end = text.find('\n', pos);
                end = end == std::string::npos ? text.size() : end + 1;
                const auto line = Normalize(text.substr(pos, end - pos));
                const std::string start = "# CMAKEFORGE BEGIN generated:", finish = "# CMAKEFORGE END generated:";
                if (line.find("CMAKEFORGE BEGIN") != std::string::npos || line.find("CMAKEFORGE END") != std::string::npos)
                {
                    const bool opening = line.compare(0, start.size(), start) == 0;
                    const auto& prefix = opening ? start : finish;
                    if (line.compare(0, prefix.size(), prefix) != 0) throw std::runtime_error("Malformed generated block marker");
                    std::string name = line.substr(prefix.size());
                    if (!name.empty() && name.back() == '\n') name.pop_back();
                    if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_") != std::string::npos)
                        throw std::runtime_error("Invalid generated block name");
                    if (opening)
                    {
                        if (!active.empty() || blocks.count(name)) throw std::runtime_error("Duplicate or nested generated block");
                        active = name;
                        begin = end;
                    }
                    else
                    {
                        if (active != name) throw std::runtime_error("Mismatched generated block");
                        blocks.emplace(name, Block{begin, pos, text.substr(begin, pos - begin)});
                        active.clear();
                    }
                }
                pos = end;
            }
            if (!active.empty()) throw std::runtime_error("Unclosed generated block");
            return blocks;
        }

        bool DebugEquivalent(const std::string& current, const std::string& next)
        {
            // Preserve quotes/comments on the historically editable debug-info setting.
            const std::regex setting(R"re(^\s*set\s*\(\s*CMAKEFORGE_DEBUG_INFO\s+"?(ON|OFF)"?\s*\)\s*(#.*)?$)re");
            auto canonical = [&](const std::string& text)
            {
                std::istringstream stream(Normalize(text));
                std::string result, line;
                while (std::getline(stream, line))
                {
                    std::smatch match;
                    result += std::regex_match(line, match, setting) ? "set(CMAKEFORGE_DEBUG_INFO " + match[1].str() + ")\n" : line + '\n';
                }
                return result;
            };
            return canonical(current) == canonical(next);
        }

        bool MergeDebugFormatting(const std::string& old, const std::string& current,
            const std::string& next, std::string& merged)
        {
            if (!DebugEquivalent(old, current)) return false;
            const std::regex setting(R"re(^\s*set\s*\(\s*CMAKEFORGE_DEBUG_INFO\s+"?(ON|OFF)"?\s*\)\s*(#.*)?$)re");
            std::istringstream local(Normalize(current)), fresh(Normalize(next));
            std::string line, saved;
            std::smatch match;
            while (std::getline(local, line)) if (std::regex_match(line, match, setting)) saved = line;
            if (saved.empty()) return false;
            merged.clear();
            while (std::getline(fresh, line))
            {
                if (std::regex_match(line, match, setting))
                {
                    const auto value = match[1].str();
                    std::regex_match(saved, match, setting);
                    saved.replace(static_cast<std::size_t>(match.position(1)), static_cast<std::size_t>(match.length(1)), value);
                    line = saved;
                }
                merged += line + '\n';
            }
            return true;
        }

        struct LineChange
        {
            std::size_t begin = 0, end = 0;
            std::vector<std::string> lines;
        };

        std::vector<std::string> Lines(const std::string& text)
        {
            std::vector<std::string> lines;
            for (std::size_t begin = 0; begin < text.size();)
            {
                auto end = text.find('\n', begin);
                end = end == std::string::npos ? text.size() : end + 1;
                lines.push_back(text.substr(begin, end - begin));
                begin = end;
            }
            return lines;
        }

        std::vector<LineChange> Changes(const std::vector<std::string>& base, const std::vector<std::string>& edited)
        {
            std::size_t first = 0, base_end = base.size(), edit_end = edited.size();
            while (first < base_end && first < edit_end && Normalize(base[first]) == Normalize(edited[first])) ++first;
            while (base_end > first && edit_end > first && Normalize(base[base_end - 1]) == Normalize(edited[edit_end - 1]))
            { --base_end; --edit_end; }
            const auto rows = base_end - first, columns = edit_end - first;
            if ((rows + 1) > 4000000 / (columns + 1))
                throw std::runtime_error("Text changes are too extensive to align safely; review/edit the generated regions");
            std::vector<unsigned> lcs((rows + 1) * (columns + 1));
            const auto at = [&](std::size_t row, std::size_t column) -> unsigned& { return lcs[row * (columns + 1) + column]; };
            for (auto row = rows; row-- > 0;)
                for (auto column = columns; column-- > 0;)
                    at(row, column) = Normalize(base[first + row]) == Normalize(edited[first + column]) ?
                        1 + at(row + 1, column + 1) : (std::max)(at(row + 1, column), at(row, column + 1));
            std::vector<LineChange> changes;
            std::size_t row = 0, column = 0;
            while (row < rows || column < columns)
            {
                if (row < rows && column < columns && Normalize(base[first + row]) == Normalize(edited[first + column]))
                { ++row; ++column; continue; }
                LineChange change;
                change.begin = first + row;
                while (row < rows || column < columns)
                {
                    if (row < rows && column < columns && Normalize(base[first + row]) == Normalize(edited[first + column])) break;
                    if (column < columns && (row == rows || at(row, column + 1) > at(row + 1, column)))
                        change.lines.push_back(edited[first + column++]);
                    else ++row;
                }
                change.end = first + row;
                // Independent single-line replacements should not conflict just because
                // they happen to be adjacent (CPU flags vs a developer's warning flags).
                if (change.end - change.begin == change.lines.size() && change.lines.size() > 1)
                {
                    for (std::size_t i = 0; i < change.lines.size(); ++i)
                        changes.push_back({change.begin + i, change.begin + i + 1, {change.lines[i]}});
                }
                else changes.push_back(std::move(change));
            }
            return changes;
        }

        std::string MergeLines(const std::string& baseline, const std::string& current,
            const std::string& next, bool keep_edits)
        {
            const auto base = Lines(baseline), local = Lines(current);
            const auto edits = Changes(base, local), generated = Changes(base, Lines(MatchNewlines(next, current)));
            std::vector<LineChange> patches;
            for (const auto& change : generated)
            {
                bool overlap = false, equal = false;
                std::ptrdiff_t shift = 0;
                for (const auto& edit : edits)
                {
                    const bool intersects = (change.begin == change.end || edit.begin == edit.end) ?
                        (change.begin <= edit.end && edit.begin <= change.end) :
                        (change.begin < edit.end && edit.begin < change.end);
                    if (intersects)
                    {
                        overlap = true;
                        equal = change.begin == edit.begin && change.end == edit.end && change.lines.size() == edit.lines.size();
                        if (equal)
                            for (std::size_t i = 0; i < change.lines.size(); ++i)
                                equal = equal && Normalize(change.lines[i]) == Normalize(edit.lines[i]);
                        if (!equal && !keep_edits) throw std::runtime_error("Both developer and generator changed the same lines");
                    }
                    if (edit.end <= change.begin)
                        shift += static_cast<std::ptrdiff_t>(edit.lines.size()) - static_cast<std::ptrdiff_t>(edit.end - edit.begin);
                }
                if (!overlap)
                    patches.push_back({static_cast<std::size_t>(static_cast<std::ptrdiff_t>(change.begin) + shift),
                        static_cast<std::size_t>(static_cast<std::ptrdiff_t>(change.end) + shift), change.lines});
            }
            auto output = local;
            for (auto patch = patches.rbegin(); patch != patches.rend(); ++patch)
            {
                output.erase(output.begin() + patch->begin, output.begin() + patch->end);
                output.insert(output.begin() + patch->begin, patch->lines.begin(), patch->lines.end());
            }
            std::string result;
            for (const auto& line : output) result += line;
            return result;
        }

        std::string MergeText(const std::string& baseline, const std::string& current, const std::string& next,
            bool keep_edits = false)
        {
            const auto b = Blocks(baseline), c = Blocks(current), n = Blocks(next);
            if (b.empty() || b.size() != c.size() || b.size() != n.size())
                throw std::runtime_error("Generated block markers missing or changed");
            struct Edit { std::size_t begin, end; std::string content; };
            std::vector<Edit> edits;
            for (const auto& item : b)
            {
                const auto& name = item.first;
                if (!c.count(name) || !n.count(name)) throw std::runtime_error("Generated block identity changed");
                const auto& old = item.second.content;
                const auto& local = c.at(name);
                const auto& fresh = n.at(name).content;
                if (Normalize(local.content) == Normalize(fresh) || Normalize(old) == Normalize(fresh) ||
                    (name == "toolchain" && DebugEquivalent(local.content, fresh))) continue;
                if (Normalize(local.content) != Normalize(old))
                {
                    std::string merged;
                    if (name == "toolchain" && MergeDebugFormatting(old, local.content, fresh, merged))
                    {
                        edits.push_back({local.begin, local.end, MatchNewlines(merged, current)});
                        continue;
                    }
                    edits.push_back({local.begin, local.end, MergeLines(old, local.content, fresh, keep_edits)});
                    continue;
                }
                edits.push_back({local.begin, local.end, MatchNewlines(fresh, current)});
            }
            std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.begin > b.begin; });
            std::string merged = current;
            for (const auto& edit : edits) merged.replace(edit.begin, edit.end - edit.begin, edit.content);
            return merged;
        }

        // Only a byte-equivalent old template (apart from encoding/newlines), or its
        // documented root user section, is safe to migrate without a historical base.
        bool MigrateLegacy(const GeneratedFileUpdate& file, std::string& migrated)
        {
            const auto current = Normalize(file.before), legacy = Normalize(file.legacy_template);
            if (legacy.empty()) return false;
            if (current == legacy)
            {
                migrated = MatchNewlines(file.generated, file.before);
                if (file.before.compare(0, 3, "\xef\xbb\xbf") == 0) migrated.insert(0, "\xef\xbb\xbf");
                return true;
            }
            if (file.relative_path != "CMakeLists.txt") return false;
            const std::string start = "# User-defined source files, include paths and libraries can be added here.\n";
            const std::string end = "# -----------------------------------------------------------------------------\n# Firmware artifacts\n";
            const auto split = legacy.find(start), suffix = legacy.find(end);
            if (split == std::string::npos || suffix == std::string::npos) return false;
            const auto prefix = legacy.substr(0, split + start.size()), tail = legacy.substr(suffix);
            if (current.size() < prefix.size() + tail.size() || current.compare(0, prefix.size(), prefix) != 0 ||
                current.compare(current.size() - tail.size(), tail.size(), tail) != 0) return false;
            const auto user = current.substr(prefix.size(), current.size() - prefix.size() - tail.size());
            migrated = file.generated;
            const auto user_start = migrated.find(start) + start.size();
            const auto user_end = migrated.find("# CMAKEFORGE BEGIN generated:artifacts", user_start);
            if (user_start < start.size() || user_end == std::string::npos) return false;
            migrated.replace(user_start, user_end - user_start, user);
            migrated = MatchNewlines(migrated, file.before);
            if (file.before.compare(0, 3, "\xef\xbb\xbf") == 0) migrated.insert(0, "\xef\xbb\xbf");
            return true;
        }

        bool AdaptLegacyText(const GeneratedFileUpdate& file, std::string& current)
        {
            auto legacy = Normalize(file.before);
            if (legacy.compare(0, 25, "# Generated by CMakeForge.") != 0) return false;
            if (file.relative_path == "CMakeLists.txt")
            {
                const std::string user = "# User-defined source files, include paths and libraries can be added here.\n";
                const std::string artifacts = "# -----------------------------------------------------------------------------\n# Firmware artifacts\n";
                const auto middle = legacy.find(user), end = legacy.find(artifacts);
                const auto project = legacy.find("project(${CMAKE_PROJECT_NAME}");
                if (middle == std::string::npos || end == std::string::npos || end <= middle || project >= middle ||
                    legacy.find(user, middle + user.size()) != std::string::npos ||
                    legacy.find(artifacts, end + artifacts.size()) != std::string::npos) return false;
                current = ManagedBlock("project", legacy.substr(0, middle)) + "\n" +
                    legacy.substr(middle, end - middle) + ManagedBlock("artifacts", legacy.substr(end));
            }
            else
            {
                const char* block = file.relative_path == ".clangd" ? "clangd" :
                    (file.relative_path == "cmake/gcc-arm-none-eabi.cmake" ? "toolchain" :
                        (file.relative_path == "cmake/embedded/CMakeLists.txt" ? "scanned-environment" : nullptr));
                if (!block) return false;
                if (!legacy.empty() && legacy.back() != '\n') legacy += '\n';
                current = ManagedBlock(block, legacy);
            }
            current = MatchNewlines(current, file.before);
            if (file.before.compare(0, 3, "\xef\xbb\xbf") == 0) current.insert(0, "\xef\xbb\xbf");
            return true;
        }

        Json LoadState(const std::string& text)
        {
            if (text.empty()) return Json{{"version", 2}, {"files", Json::object()}, {"deletedFiles", Json::array()}};
            auto state = Json::parse(text);
            if ((state.at("version") != 1 && state.at("version") != 2) || !state.at("files").is_object()) throw std::runtime_error("Unsupported generation baseline");
            for (const auto& item : state["files"].items())
                if (!OutputPaths.count(item.key()) || !item.value().is_string()) throw std::runtime_error("Invalid generation baseline entry");
            // Version 1 pinned whole files. Drop that policy, retaining the generated
            // baselines so existing edits participate in normal three-way merging.
            state.erase("developerOwned");
            state["version"] = 2;
            if (!state.contains("deletedFiles")) state["deletedFiles"] = Json::array();
            if (!state["deletedFiles"].is_array()) throw std::runtime_error("Invalid deletion list");
            for (const auto& path : state["deletedFiles"])
                if (!path.is_string() || !OutputPaths.count(path.get<std::string>())) throw std::runtime_error("Invalid deleted path");
            return state;
        }

        bool Same(const fs::path& root, const std::string& path, bool existed, const std::string& text)
        {
            bool exists;
            const auto current = Read(root, path, exists);
            return exists == existed && current == text;
        }
        void Lock(const fs::path& root, Handle& lock)
        {
            SafePath(root, "@cache/update.lock");
            fs::create_directories(GenerationCacheDirectory(root));
            lock.value = CreateFileW(Destination(root, "@cache/update.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            if (lock.value == INVALID_HANDLE_VALUE) throw std::runtime_error("Another generation/recovery is running, or state directory is not writable");
        }
        std::string RecoveryBefore(const Json& entry)
        {
            if (!entry.contains("beforeHex")) return entry.at("before").get<std::string>();
            const auto hex = entry.at("beforeHex").get<std::string>();
            if (hex.size() % 2) throw std::runtime_error("Invalid recovery bytes");
            const auto digit = [](char value) -> unsigned
            {
                if (value >= '0' && value <= '9') return static_cast<unsigned>(value - '0');
                if (value >= 'a' && value <= 'f') return static_cast<unsigned>(value - 'a' + 10);
                throw std::runtime_error("Invalid recovery bytes");
            };
            std::string bytes;
            bytes.reserve(hex.size() / 2);
            for (std::size_t i = 0; i < hex.size(); i += 2)
                bytes.push_back(static_cast<char>(digit(hex[i]) * 16 + digit(hex[i + 1])));
            return bytes;
        }

        std::string RecoveryHex(const std::string& bytes)
        {
            constexpr char digits[] = "0123456789abcdef";
            std::string hex;
            hex.reserve(bytes.size() * 2);
            for (unsigned char byte : bytes)
            {
                hex += digits[byte >> 4];
                hex += digits[byte & 15];
            }
            return hex;
        }

        void Recover(const fs::path& root, const char* journal_path = JournalPath)
        {
            bool exists;
            const auto content = Read(root, journal_path, exists);
            if (!exists) return;
            const auto journal = Json::parse(content);
            if (journal.at("version") != 1 || !journal.at("files").is_array()) throw std::runtime_error("Invalid recovery journal");
            std::set<std::string> paths;
            for (const auto& entry : journal["files"])
            {
                const auto path = entry.at("path").get<std::string>();
                if (!DeletionPaths().count(path) || !paths.insert(path).second)
                    throw std::runtime_error("Invalid recovery destination");
                const auto before = RecoveryBefore(entry), after = entry.at("after").get<std::string>();
                if (!Same(root, path, entry.at("existed").get<bool>(), before) &&
                    !Same(root, path, entry.value("afterExists", true), after))
                    throw std::runtime_error("Recovery stopped: file changed after interruption: " + path);
            }
            for (auto iterator = journal["files"].rbegin(); iterator != journal["files"].rend(); ++iterator)
            {
                const auto& entry = *iterator;
                const auto path = entry.at("path").get<std::string>();
                const bool existed = entry.at("existed").get<bool>();
                const auto before = RecoveryBefore(entry);
                if (!Same(root, path, existed, before))
                {
                    if (!Same(root, path, entry.value("afterExists", true), entry.at("after").get<std::string>()))
                        throw std::runtime_error("Recovery destination changed: " + path);
                    if (existed) Replace(root, path, Stage(root, before, path));
                    else { SafePath(root, path); fs::remove(Destination(root, path)); }
                }
                if (existed && entry.contains("attributes") &&
                    !SetFileAttributesW(Destination(root, path).c_str(), entry["attributes"].get<DWORD>()))
                    throw std::runtime_error("Could not restore file attributes: " + path);
            }
            SafePath(root, journal_path);
            fs::remove(Destination(root, journal_path));
        }
    }

    std::string ManagedBlock(const std::string& name, const std::string& content)
    {
        return "# CMAKEFORGE BEGIN generated:" + name + "\n" + content +
            "# CMAKEFORGE END generated:" + name + "\n";
    }

    bool PrepareGeneratedUpdates(GenerationPlan& plan)
    {
        try
        {
            plan.project_root = fs::absolute(plan.project_root).lexically_normal();
            if (HasPendingGeneratedUpdates(plan.project_root))
                throw std::runtime_error("An interrupted operation requires recovery before generation");
            bool pending;
            Read(plan.project_root, JournalPath, pending);
            if (pending) throw std::runtime_error("An interrupted update requires recovery before generation (.cmakeforge/pending-update.json)");
            Read(plan.project_root, DeleteJournalPath, pending);
            if (pending) throw std::runtime_error("An interrupted deletion requires recovery before generation (.cmakeforge/pending-delete.json)");
            plan.state_before = Read(plan.project_root, StatePath, plan.state_existed);
            if (plan.state_existed && plan.state_before.empty()) throw std::runtime_error("Empty generation baseline; restore it or review migration");
            plan.legacy_state_before.clear();
            plan.legacy_state_existed = false;
            if (!plan.state_existed)
                plan.legacy_state_before = Read(plan.project_root, LegacyStatePath, plan.legacy_state_existed);
            const auto state = LoadState(plan.state_existed ? plan.state_before : plan.legacy_state_before);
            for (auto& file : plan.files)
            {
                if (!OutputPaths.count(file.relative_path)) throw std::runtime_error("Unknown generated destination");
                file.before = Read(plan.project_root, file.relative_path, file.existed);
                file.after = file.generated;
                file.conflict.clear();
                file.can_keep_edits = false;
                file.keep_absent = false;
                file.kept_edits.clear();
                const auto& files = state.at("files");
                if (file.initialize_only)
                {
                    if (file.existed) file.after = file.before;
                    else if (files.contains(file.relative_path)) { file.keep_absent = true; file.after.clear(); }
                    continue;
                }
                const bool has_base = files.contains(file.relative_path);
                if (!file.existed)
                {
                    if (has_base)
                    {
                        file.keep_absent = true;
                        file.can_keep_edits = true;
                        file.after.clear();
                        const auto& deleted = state.at("deletedFiles");
                        if (std::find(deleted.begin(), deleted.end(), file.relative_path) == deleted.end())
                            file.conflict = "Developer deleted this file; keep the deletion or explicitly regenerate it";
                    }
                    continue;
                }
                if (!has_base && file.before.empty()) continue;
                std::string current = file.before;
                const bool json = file.relative_path.size() >= 5 && file.relative_path.substr(file.relative_path.size() - 5) == ".json";
                if (!json && current.find("# CMAKEFORGE BEGIN generated:") == std::string::npos)
                {
                    std::string migrated;
                    if (MigrateLegacy(file, migrated)) current = std::move(migrated);
                    else if (!AdaptLegacyText(file, current))
                    {
                        file.conflict = "Cannot identify generated/user regions. Repair or migrate the file before merging";
                        continue;
                    }
                }
                const std::string baseline = has_base ? files.at(file.relative_path).get<std::string>() : file.generated;
                const auto merge = [&](bool keep, std::string& output, std::string& error)
                {
                    try
                    {
                        if (json) return MergeJsonConfiguration(baseline, current, file.generated,
                            file.relative_path != "CMakePresets.json", output, error, keep);
                        output = MergeText(baseline, current, file.generated, keep);
                        return true;
                    }
                    catch (const std::exception& exception) { error = exception.what(); return false; }
                };
                std::string preservation_error;
                file.can_keep_edits = merge(true, file.kept_edits, preservation_error);
                if (!has_base && Normalize(file.before) != Normalize(file.generated))
                {
                    std::string migrated;
                    if (!MigrateLegacy(file, migrated))
                    {
                        file.conflict = file.can_keep_edits ?
                            "No historical baseline. Review adoption: differences will be preserved as developer edits" : preservation_error;
                        continue;
                    }
                    file.after = std::move(migrated);
                    file.kept_edits = file.after;
                    file.can_keep_edits = true;
                    continue;
                }
                if (!merge(false, file.after, file.conflict) && file.conflict.empty()) file.conflict = preservation_error;

            }
            return true;
        }
        catch (const std::exception& exception) { plan.error = exception.what(); return false; }
    }

    bool CommitGeneratedUpdates(GenerationPlan& plan, std::string& error)
    {
        bool journal_written = false;
        Handle lock;
        std::vector<fs::path> stages;
        try
        {
            if (!plan.error.empty()) throw std::runtime_error(plan.error);
            for (const auto& file : plan.files)
            {
                if (!file.conflict.empty() && file.resolution == GenerationResolution::Automatic)
                    throw std::runtime_error("Unresolved conflict: " + file.relative_path + ": " + file.conflict);
                if (file.resolution == GenerationResolution::KeepEdits && !file.can_keep_edits)
                    throw std::runtime_error("Cannot safely retain edits: " + file.relative_path);
                if (file.existed && file.resolution == GenerationResolution::UseGenerated)
                    throw std::runtime_error("Regeneration cannot replace an existing file's handwritten contents: " + file.relative_path);
            }
            Lock(plan.project_root, lock);
            bool pending;
            Read(plan.project_root, JournalPath, pending);
            if (pending) throw std::runtime_error("Pending transaction requires recovery");
            Read(plan.project_root, DeleteJournalPath, pending);
            if (pending) throw std::runtime_error("Pending deletion requires recovery");
            if (!Same(plan.project_root, StatePath, plan.state_existed, plan.state_before))
                throw std::runtime_error("Baseline changed since preview; scan again");
            if (!plan.state_existed && !Same(plan.project_root, LegacyStatePath, plan.legacy_state_existed, plan.legacy_state_before))
                throw std::runtime_error("Legacy baseline changed since preview; scan again");
            if (HasPendingGeneratedUpdates(plan.project_root)) throw std::runtime_error("Pending transaction requires recovery");
            auto state = LoadState(plan.state_existed ? plan.state_before : plan.legacy_state_before);
            Json journal = {{"version", 1}, {"files", Json::array()}};
            for (auto& file : plan.files)
            {
                if (!OutputPaths.count(file.relative_path)) throw std::runtime_error("Unknown output path");
                if (!Same(plan.project_root, file.relative_path, file.existed, file.before))
                    throw std::runtime_error("File changed since preview; scan again: " + file.relative_path);
                if (file.resolution == GenerationResolution::KeepEdits) file.after = file.kept_edits;
                else if (file.resolution == GenerationResolution::UseGenerated) file.after = file.generated;
                auto& deleted = state["deletedFiles"];
                deleted.erase(std::remove(deleted.begin(), deleted.end(), file.relative_path), deleted.end());
                if (file.keep_absent && file.resolution != GenerationResolution::UseGenerated) deleted.push_back(file.relative_path);
                state["files"][file.relative_path] = file.generated;
                if ((file.keep_absent && file.resolution != GenerationResolution::UseGenerated) ||
                    (file.existed && file.before == file.after)) continue;
                journal["files"].push_back({{"path", file.relative_path}, {"existed", file.existed}, {"before", file.before}, {"after", file.after}});
            }
            const auto state_after = state.dump(2) + '\n';
            if (state_after != plan.state_before)
                journal["files"].push_back({{"path", StatePath}, {"existed", plan.state_existed}, {"before", plan.state_before}, {"after", state_after}});
            if (journal["files"].empty()) return true;
            // Stage every replacement before changing any destination. The durable journal
            // contains old AND new bytes, allowing verified rollback after process failure.
            for (const auto& entry : journal["files"])
                stages.push_back(Stage(plan.project_root, entry["after"].get<std::string>(), entry["path"].get<std::string>()));
            const auto journal_stage = Stage(plan.project_root, journal.dump(2) + '\n');
            stages.push_back(journal_stage);
            Replace(plan.project_root, JournalPath, journal_stage);
            journal_written = true;
            for (std::size_t i = 0; i < journal["files"].size(); ++i)
            {
                const auto& entry = journal["files"][i];
                const auto path = entry["path"].get<std::string>();
                if (!Same(plan.project_root, path, entry["existed"].get<bool>(), entry["before"].get<std::string>()))
                    throw std::runtime_error("File changed during generation: " + path);
                Replace(plan.project_root, path, stages[i]);
            }
            // Keep one complete previous transaction as a backup; pending is removed by
            // the rename only after every output and the baseline have been committed.
            Replace(plan.project_root, "@cache/last-update.json", Destination(plan.project_root, JournalPath));
            return true;
        }
        catch (const std::exception& exception)
        {
            error = exception.what();
            if (journal_written)
            {
                try { Recover(plan.project_root); error += " Previous contents restored."; }
                catch (const std::exception& recovery) { error += " Recovery required: " + std::string(recovery.what()); }
            }
            for (const auto& path : stages) { std::error_code ignored; fs::remove(path, ignored); }
            return false;
        }
    }

    bool PrepareGeneratedDeletion(const fs::path& root, GeneratedDeletionPlan& plan)
    {
        plan = {};
        try
        {
            if (root.empty() || !root.is_absolute() || !fs::is_directory(root))
                throw std::runtime_error("Select an existing absolute project directory");
            plan.project_root = fs::absolute(root).lexically_normal();
            if (HasPendingGeneratedUpdates(plan.project_root)) throw std::runtime_error("Recover the pending operation before deleting configuration");
            bool pending;
            Read(plan.project_root, JournalPath, pending);
            if (pending) throw std::runtime_error("Recover the pending generation transaction before deleting configuration");
            Read(plan.project_root, DeleteJournalPath, pending);
            if (pending) throw std::runtime_error("Recover the pending deletion before deleting configuration");
            for (const auto& path : DeletionPaths())
            {
                GeneratedFileUpdate file;
                file.relative_path = path;
                file.before = Read(plan.project_root, path, file.existed);
                plan.checked_paths.push_back(path);
                if (file.existed) plan.files.push_back(std::move(file));
            }
            plan.prepared = true;
            return true;
        }
        catch (const std::exception& exception) { plan.error = exception.what(); return false; }
    }

    bool DeleteGeneratedConfiguration(GeneratedDeletionPlan& plan, bool confirmed, std::string& error)
    {
        bool journal_written = false;
        Handle lock;
        try
        {
            if (!confirmed) throw std::runtime_error("Deletion requires explicit confirmation");
            if (!plan.prepared || !plan.error.empty()) throw std::runtime_error("Prepare a fresh deletion preview first");
            Lock(plan.project_root, lock);
            GeneratedDeletionPlan fresh;
            if (!PrepareGeneratedDeletion(plan.project_root, fresh)) throw std::runtime_error(fresh.error);
            if (fresh.checked_paths != plan.checked_paths || fresh.files.size() != plan.files.size())
                throw std::runtime_error("Configuration files changed since confirmation preview; review again");
            Json journal = {{"version", 1}, {"files", Json::array()}};
            for (std::size_t i = 0; i < plan.files.size(); ++i)
            {
                const auto& file = plan.files[i];
                if (fresh.files[i].relative_path != file.relative_path || fresh.files[i].before != file.before)
                    throw std::runtime_error("File changed since deletion preview: " + file.relative_path);
                const auto attributes = GetFileAttributesW(Destination(plan.project_root, file.relative_path).c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES) throw std::runtime_error("Cannot inspect deletion file attributes");
                journal["files"].push_back({{"path", file.relative_path}, {"existed", true},
                    {"beforeHex", RecoveryHex(file.before)}, {"after", ""}, {"afterExists", false}, {"attributes", attributes}});
            }
            if (plan.files.empty()) return true;
            Replace(plan.project_root, DeleteJournalPath, Stage(plan.project_root, journal.dump(2) + '\n'));
            journal_written = true;
            for (const auto& entry : journal["files"])
            {
                const auto path = entry["path"].get<std::string>();
                if (!Same(plan.project_root, path, true, RecoveryBefore(entry)))
                    throw std::runtime_error("File changed during deletion: " + path);
                const auto target = Destination(plan.project_root, path);
                const DWORD attributes = entry["attributes"].get<DWORD>();
                if ((attributes & FILE_ATTRIBUTE_READONLY) && !SetFileAttributesW(target.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY))
                    throw std::runtime_error("Cannot remove read-only attribute: " + path);
                if (!DeleteFileW(target.c_str()))
                {
                    SetFileAttributesW(target.c_str(), attributes);
                    throw std::runtime_error("Cannot delete configuration file: " + path);
                }
            }
            SafePath(plan.project_root, DeleteJournalPath);
            fs::remove(Destination(plan.project_root, DeleteJournalPath));
            plan.prepared = false;
            return true;
        }
        catch (const std::exception& exception)
        {
            error = exception.what();
            if (journal_written)
            {
                try { Recover(plan.project_root, DeleteJournalPath); error += " Deleted files restored."; }
                catch (const std::exception& recovery) { error += " Recovery required: " + std::string(recovery.what()); }
            }
            return false;
        }
    }

    bool HasPendingGeneratedUpdates(const fs::path& root)
    {
        try
        {
            for (const char* path : {JournalPath, DeleteJournalPath, ".cmakeforge/pending-update.json", ".cmakeforge/pending-delete.json"})
                if (fs::exists(Destination(root, path))) return true;
            return false;
        }
        catch (const std::exception&) { return true; }
    }

    bool RecoverGeneratedUpdates(const fs::path& root, std::string& error)
    {
        try
        {
            const auto absolute = fs::absolute(root).lexically_normal();
            Handle lock;
            Lock(absolute, lock);
            std::vector<const char*> pending;
            for (const char* path : {JournalPath, DeleteJournalPath, ".cmakeforge/pending-update.json", ".cmakeforge/pending-delete.json"})
            {
                bool exists;
                Read(absolute, path, exists);
                if (exists) pending.push_back(path);
            }
            if (pending.size() > 1) throw std::runtime_error("Ambiguous pending transactions; preserve records for manual recovery");
            if (!pending.empty()) Recover(absolute, pending.front());
            return true;
        }
        catch (const std::exception& exception) { error = exception.what(); return false; }
    }
}
