#include "scripting/ScriptProtection.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace rme {

namespace {

namespace fs = std::filesystem;

struct SourceLine {
    std::string text;
    std::string ending; // "", "\n" or "\r\n"
};

std::vector<SourceLine> splitLines(const std::string& content) {
    std::vector<SourceLine> lines;
    size_t pos = 0;
    while (pos < content.size()) {
        const size_t nl = content.find('\n', pos);
        if (nl == std::string::npos) {
            lines.push_back({content.substr(pos), {}});
            break;
        }
        std::string text = content.substr(pos, nl - pos);
        std::string ending = "\n";
        if (!text.empty() && text.back() == '\r') {
            text.pop_back();
            ending = "\r\n";
        }
        lines.push_back({std::move(text), std::move(ending)});
        pos = nl + 1;
    }
    return lines;
}

void appendLine(std::string& out, const SourceLine& line) {
    out += line.text;
    out += line.ending;
}

std::string trimCopy(std::string_view text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' ||
                           text[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' ||
                           text[end - 1] == '\r' || text[end - 1] == '\n')) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

std::string sanitizeBlockLabel(const std::string& raw) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), 128));
    bool pendingSpace = false;
    for (unsigned char c : raw) {
        if (c < 0x20 || c == 0x7f || c == '(' || c == ')') {
            if (!out.empty()) pendingSpace = true;
            continue;
        }
        if (c == ' ' || c == '\t') {
            if (!out.empty()) pendingSpace = true;
            continue;
        }
        if (pendingSpace && !out.empty()) out.push_back(' ');
        pendingSpace = false;
        out.push_back(static_cast<char>(c));
        if (out.size() >= 128) break;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

enum class MarkerKind { None, Begin, End };

struct MarkerInfo {
    MarkerKind kind = MarkerKind::None;
    std::string label;
};

std::string parseMarkerLabel(std::string_view rest) {
    const std::string trimmed = trimCopy(rest);
    if (trimmed.empty()) return {};
    if (trimmed.front() == '(') {
        const size_t close = trimmed.find(')');
        if (close != std::string::npos) {
            return trimCopy(std::string_view(trimmed).substr(1, close - 1));
        }
        return trimCopy(std::string_view(trimmed).substr(1));
    }
    return trimmed;
}

MarkerInfo classifyMarkerLine(const std::string& text) {
    size_t start = 0;
    while (start < text.size() &&
           (text[start] == ' ' || text[start] == '\t' || text[start] == '\r')) {
        ++start;
    }
    if (start >= text.size()) return {};
    const std::string_view line(text.data() + start, text.size() - start);

    auto matchPrefix = [&](const char* prefix) -> std::pair<bool, std::string_view> {
        const std::string_view p(prefix);
        if (line.size() < p.size() || line.substr(0, p.size()) != p) return {false, {}};
        const std::string_view rest = line.substr(p.size());
        if (!rest.empty()) {
            const char c = rest.front();
            if (c != ' ' && c != '\t' && c != '(' && c != '\r') return {false, {}};
        }
        return {true, rest};
    };

    const auto begin = matchPrefix(kAutoBeginPrefix);
    if (begin.first) return {MarkerKind::Begin, parseMarkerLabel(begin.second)};
    const auto end = matchPrefix(kAutoEndMarker);
    if (end.first) return {MarkerKind::End, parseMarkerLabel(end.second)};
    return {};
}

struct ParsedBlock {
    size_t beginLine = 0;
    size_t endLine = 0;
    std::string label;
};

struct ParseResult {
    bool ok = true;
    std::string error;
    std::vector<ParsedBlock> blocks;
};

ParseResult parseBlocks(const std::vector<SourceLine>& lines) {
    ParseResult result;
    bool inBlock = false;
    size_t beginLine = 0;
    std::string label;
    for (size_t i = 0; i < lines.size(); ++i) {
        const MarkerInfo marker = classifyMarkerLine(lines[i].text);
        if (marker.kind == MarkerKind::Begin) {
            if (inBlock) {
                result.ok = false;
                result.error = "nested auto-generated begin marker at line " +
                               std::to_string(i + 1);
                result.blocks.clear();
                return result;
            }
            inBlock = true;
            beginLine = i;
            label = marker.label;
        } else if (marker.kind == MarkerKind::End) {
            if (!inBlock) {
                result.ok = false;
                result.error = "unexpected auto-generated end marker at line " +
                               std::to_string(i + 1);
                result.blocks.clear();
                return result;
            }
            ParsedBlock block;
            block.beginLine = beginLine;
            block.endLine = i;
            block.label = label;
            result.blocks.push_back(std::move(block));
            inBlock = false;
        }
    }
    if (inBlock) {
        result.ok = false;
        result.error = "unclosed auto-generated block starting at line " +
                       std::to_string(beginLine + 1);
        result.blocks.clear();
    }
    return result;
}

std::string blockText(const std::vector<SourceLine>& lines, size_t beginLine, size_t endLine) {
    std::string out;
    for (size_t i = beginLine; i <= endLine && i < lines.size(); ++i) appendLine(out, lines[i]);
    return out;
}

std::vector<std::string> splitDiffLines(const std::string& text) {
    std::vector<std::string> lines;
    if (text.empty()) return lines;
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) {
            std::string line = text.substr(pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(std::move(line));
            break;
        }
        std::string line = text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        pos = nl + 1;
    }
    return lines;
}

} // namespace

std::string wrapAutoBlock(const std::string& content, const std::string& blockId) {
    const std::string label = sanitizeBlockLabel(blockId);
    std::string out;
    out.reserve(content.size() + label.size() + 128);
    out += kAutoBeginPrefix;
    if (!label.empty()) {
        out += " (";
        out += label;
        out += ")";
    }
    out += '\n';
    if (!content.empty()) {
        out += content;
        if (content.back() != '\n') out += '\n';
    }
    out += kAutoEndMarker;
    out += '\n';
    return out;
}

std::string makeAutoBlock(const std::string& content, const std::string& blockId) {
    return wrapAutoBlock(content, blockId);
}

bool hasAutoGeneratedBlocks(const std::string& content) {
    const std::vector<SourceLine> lines = splitLines(content);
    const ParseResult parsed = parseBlocks(lines);
    return parsed.ok && !parsed.blocks.empty();
}

BlockMergeResult mergeAutoGeneratedBlocks(const std::string& existing,
                                          const std::string& generated,
                                          const std::string& blockId) {
    BlockMergeResult result;
    const std::string safeBlockId = sanitizeBlockLabel(blockId);
    const std::vector<SourceLine> existingLines = splitLines(existing);
    const ParseResult existingParsed = parseBlocks(existingLines);
    if (!existingParsed.ok) {
        result.success = false;
        result.hadMarkers = false;
        result.changed = false;
        result.content = existing;
        result.updatedBlocks = 0;
        result.error = existingParsed.error;
        return result;
    }
    if (existingParsed.blocks.empty()) {
        result.success = true;
        result.hadMarkers = false;
        result.changed = (existing != generated);
        result.content = generated;
        result.updatedBlocks = 0;
        return result;
    }

    const std::vector<SourceLine> generatedLines = splitLines(generated);
    const ParseResult generatedParsed = parseBlocks(generatedLines);
    if (!generatedParsed.ok) {
        result.success = false;
        result.hadMarkers = false;
        result.changed = false;
        result.content = existing;
        result.updatedBlocks = 0;
        result.error = "generated content: " + generatedParsed.error;
        return result;
    }

    struct GeneratedBlock {
        std::string label;
        std::string body;
        std::string fullText;
    };
    std::vector<GeneratedBlock> generatedBlocks;
    if (generatedParsed.blocks.empty()) {
        if (!generated.empty()) {
            GeneratedBlock block;
            block.label = safeBlockId;
            block.body = generated;
            block.fullText = wrapAutoBlock(generated, safeBlockId);
            generatedBlocks.push_back(std::move(block));
        }
    } else {
        generatedBlocks.reserve(generatedParsed.blocks.size());
        for (const ParsedBlock& pb : generatedParsed.blocks) {
            GeneratedBlock block;
            block.label = pb.label.empty() ? safeBlockId : pb.label;
            for (size_t i = pb.beginLine + 1; i < pb.endLine; ++i) {
                appendLine(block.body, generatedLines[i]);
            }
            block.fullText = blockText(generatedLines, pb.beginLine, pb.endLine);
            generatedBlocks.push_back(std::move(block));
        }
    }

    if (generatedBlocks.empty()) {
        result.success = true;
        result.hadMarkers = true;
        result.changed = false;
        result.content = existing;
        result.updatedBlocks = 0;
        return result;
    }

    std::vector<int> generatedToExisting(generatedBlocks.size(), -1);
    std::vector<bool> existingUsed(existingParsed.blocks.size(), false);
    for (size_t gi = 0; gi < generatedBlocks.size(); ++gi) {
        const std::string& label = generatedBlocks[gi].label;
        int match = -1;
        if (!label.empty()) {
            for (size_t ei = 0; ei < existingParsed.blocks.size(); ++ei) {
                if (!existingUsed[ei] && existingParsed.blocks[ei].label == label) {
                    match = static_cast<int>(ei);
                    break;
                }
            }
            if (match < 0 && gi < existingParsed.blocks.size() && !existingUsed[gi] &&
                existingParsed.blocks[gi].label.empty()) {
                match = static_cast<int>(gi);
            }
        } else {
            for (size_t ei = gi; ei < existingParsed.blocks.size(); ++ei) {
                if (!existingUsed[ei]) {
                    match = static_cast<int>(ei);
                    break;
                }
            }
            if (match < 0) {
                for (size_t ei = 0; ei < existingParsed.blocks.size(); ++ei) {
                    if (!existingUsed[ei]) {
                        match = static_cast<int>(ei);
                        break;
                    }
                }
            }
        }
        generatedToExisting[gi] = match;
        if (match >= 0) existingUsed[static_cast<size_t>(match)] = true;
    }

    std::vector<int> existingToGenerated(existingParsed.blocks.size(), -1);
    for (size_t gi = 0; gi < generatedToExisting.size(); ++gi) {
        if (generatedToExisting[gi] >= 0) {
            existingToGenerated[static_cast<size_t>(generatedToExisting[gi])] =
                static_cast<int>(gi);
        }
    }

    std::string out;
    out.reserve(existing.size() + generated.size());
    size_t cursor = 0;
    size_t updatedBlocks = 0;
    for (size_t ei = 0; ei < existingParsed.blocks.size(); ++ei) {
        const ParsedBlock& block = existingParsed.blocks[ei];
        for (size_t li = cursor; li < block.beginLine; ++li) appendLine(out, existingLines[li]);
        appendLine(out, existingLines[block.beginLine]);

        const int gi = existingToGenerated[ei];
        if (gi >= 0) {
            const std::string& body = generatedBlocks[static_cast<size_t>(gi)].body;
            if (!body.empty()) {
                if (out.empty() || out.back() != '\n') out.push_back('\n');
                out += body;
                if (out.back() != '\n') out.push_back('\n');
            }
            ++updatedBlocks;
        } else {
            for (size_t li = block.beginLine + 1; li < block.endLine; ++li) {
                appendLine(out, existingLines[li]);
            }
        }
        appendLine(out, existingLines[block.endLine]);
        cursor = block.endLine + 1;
    }
    for (size_t li = cursor; li < existingLines.size(); ++li) appendLine(out, existingLines[li]);

    for (size_t gi = 0; gi < generatedBlocks.size(); ++gi) {
        if (generatedToExisting[gi] >= 0) continue;
        const std::string& text = generatedBlocks[gi].fullText;
        if (!text.empty()) {
            if (!out.empty() && out.back() != '\n') out.push_back('\n');
            out += text;
        }
        ++updatedBlocks;
    }

    result.success = true;
    result.hadMarkers = true;
    result.content = std::move(out);
    result.updatedBlocks = updatedBlocks;
    result.changed = (result.content != existing);
    return result;
}

std::vector<DiffLine> diffLines(const std::string& before, const std::string& after) {
    const std::vector<std::string> a = splitDiffLines(before);
    const std::vector<std::string> b = splitDiffLines(after);

    size_t prefix = 0;
    while (prefix < a.size() && prefix < b.size() && a[prefix] == b[prefix]) ++prefix;
    size_t suffix = 0;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix &&
           a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix]) {
        ++suffix;
    }

    std::vector<DiffLine> out;
    out.reserve(a.size() + b.size());
    for (size_t i = 0; i < prefix; ++i) {
        out.push_back({DiffLineKind::Context, a[i]});
    }

    const size_t aBegin = prefix;
    const size_t aEnd = a.size() - suffix;
    const size_t bBegin = prefix;
    const size_t bEnd = b.size() - suffix;
    const size_t n = aEnd - aBegin;
    const size_t m = bEnd - bBegin;
    constexpr uint64_t kMaxLcsCells = 4'000'000;

    if (n > 0 && m > 0 &&
        static_cast<uint64_t>(n) <= kMaxLcsCells / static_cast<uint64_t>(m)) {
        const size_t cols = m + 1;
        std::vector<uint32_t> dp((n + 1) * cols, 0);
        for (size_t ii = n; ii > 0; --ii) {
            const size_t i = ii - 1;
            for (size_t jj = m; jj > 0; --jj) {
                const size_t j = jj - 1;
                if (a[aBegin + i] == b[bBegin + j]) {
                    dp[i * cols + j] = dp[(i + 1) * cols + (j + 1)] + 1;
                } else {
                    dp[i * cols + j] = std::max(dp[(i + 1) * cols + j], dp[i * cols + (j + 1)]);
                }
            }
        }
        size_t i = 0;
        size_t j = 0;
        while (i < n && j < m) {
            if (a[aBegin + i] == b[bBegin + j]) {
                out.push_back({DiffLineKind::Context, a[aBegin + i]});
                ++i;
                ++j;
            } else if (dp[(i + 1) * cols + j] >= dp[i * cols + (j + 1)]) {
                out.push_back({DiffLineKind::Removed, a[aBegin + i]});
                ++i;
            } else {
                out.push_back({DiffLineKind::Added, b[bBegin + j]});
                ++j;
            }
        }
        while (i < n) {
            out.push_back({DiffLineKind::Removed, a[aBegin + i]});
            ++i;
        }
        while (j < m) {
            out.push_back({DiffLineKind::Added, b[bBegin + j]});
            ++j;
        }
    } else {
        for (size_t i = aBegin; i < aEnd; ++i) {
            out.push_back({DiffLineKind::Removed, a[i]});
        }
        for (size_t j = bBegin; j < bEnd; ++j) {
            out.push_back({DiffLineKind::Added, b[j]});
        }
    }

    for (size_t i = 0; i < suffix; ++i) {
        out.push_back({DiffLineKind::Context, a[a.size() - suffix + i]});
    }
    return out;
}

std::string formatUnifiedDiff(const std::string& beforeLabel, const std::string& afterLabel,
                              const std::string& before, const std::string& after) {
    if (before == after) return {};
    const std::vector<DiffLine> lines = diffLines(before, after);
    bool hasChanges = false;
    for (const DiffLine& line : lines) {
        if (line.kind != DiffLineKind::Context) {
            hasChanges = true;
            break;
        }
    }
    if (!hasChanges) return {};

    const size_t beforeCount = splitDiffLines(before).size();
    const size_t afterCount = splitDiffLines(after).size();
    std::string out;
    out.reserve(before.size() + after.size() + 128);
    out += "--- ";
    out += beforeLabel;
    out += "\n+++ ";
    out += afterLabel;
    out += "\n@@ -1,";
    out += std::to_string(beforeCount);
    out += " +1,";
    out += std::to_string(afterCount);
    out += " @@\n";
    for (const DiffLine& line : lines) {
        char prefix = ' ';
        if (line.kind == DiffLineKind::Added) prefix = '+';
        else if (line.kind == DiffLineKind::Removed) prefix = '-';
        out.push_back(prefix);
        out += line.text;
        out.push_back('\n');
    }
    return out;
}

bool writeTextFileAtomic(const std::string& path, const std::string& content,
                         std::string* error) {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return false;
    };
    if (error) error->clear();
    if (path.empty()) return fail("cannot write file: path is empty");

    std::string tmpPath;
    auto cleanupTmp = [&tmpPath]() {
        if (tmpPath.empty()) return;
        std::error_code ec;
        fs::remove(fs::path(tmpPath), ec);
    };
    try {
        const fs::path dst(path);
        if (dst.filename().empty()) {
            return fail("cannot write file: invalid path '" + path + "'");
        }
        const fs::path parent = dst.parent_path();
        if (!parent.empty()) {
            std::error_code ec;
            fs::create_directories(parent, ec);
            if (ec) {
                std::error_code ec2;
                if (!fs::is_directory(parent, ec2)) {
                    return fail("cannot create directory '" + parent.string() + "': " +
                                ec.message());
                }
            }
        }
        tmpPath = path + ".rme.tmp";
        {
            std::ofstream out(fs::path(tmpPath), std::ios::binary | std::ios::trunc);
            if (!out) {
                cleanupTmp();
                return fail("cannot open temporary file '" + tmpPath + "' for writing");
            }
            if (!content.empty()) {
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
            }
            out.flush();
            if (!out) {
                out.close();
                cleanupTmp();
                return fail("failed to write temporary file '" + tmpPath + "'");
            }
            out.close();
            if (!out) {
                cleanupTmp();
                return fail("failed to finalize temporary file '" + tmpPath + "'");
            }
        }
#ifdef _WIN32
        const std::wstring wtmp = fs::path(tmpPath).wstring();
        const std::wstring wdst = dst.wstring();
        if (!MoveFileExW(wtmp.c_str(), wdst.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const unsigned long err = GetLastError();
            cleanupTmp();
            return fail("failed to replace file '" + path + "' (Windows error " +
                        std::to_string(err) + ")");
        }
        tmpPath.clear();
#else
        std::error_code renameEc;
        fs::rename(fs::path(tmpPath), dst, renameEc);
        if (renameEc) {
            cleanupTmp();
            return fail("failed to replace file '" + path + "': " + renameEc.message());
        }
        tmpPath.clear();
#endif
        return true;
    } catch (const std::exception& e) {
        cleanupTmp();
        return fail("failed to write file '" + path + "': " + e.what());
    } catch (...) {
        cleanupTmp();
        return fail("failed to write file '" + path + "'");
    }
}

} // namespace rme
