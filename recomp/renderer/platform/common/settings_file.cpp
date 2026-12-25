#include "platform/settings_file.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>

#include "core/files.h"

namespace platform {
namespace {

std::string_view trimmed(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

bool same_letters(std::string_view a, std::string_view b)
{
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](char x, char y) { return lower(x) == lower(y); });
}

// Whole numbers and others alike go through strtod: arm64's library has no from_chars for floating numbers yet.
std::optional<double> parsed(const std::string &s)
{
    char *end = nullptr;
    const double value = std::strtod(s.c_str(), &end);
    if (s.empty() || end != s.c_str() + s.size()) return std::nullopt;
    return value;
}

} // namespace

SettingsFile::SettingsFile(std::filesystem::path file) : file_(std::move(file))
{
    core::Result<core::Bytes> bytes = core::read_file(file_);
    if (!bytes) return;
    std::string text(bytes->size(), '\0');
    if (!text.empty()) std::memcpy(text.data(), bytes->data(), text.size());
    std::string_view rest = text;
    if (rest.starts_with("\xef\xbb\xbf")) rest.remove_prefix(3);
    std::string section;
    while (!rest.empty()) {
        const std::size_t end = rest.find('\n');
        const std::string_view line = trimmed(rest.substr(0, end));
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        const std::size_t equals = line.find('=');
        if (line.starts_with('[') && line.ends_with(']')) {
            section = trimmed(line.substr(1, line.size() - 2));
            lines_.push_back({section, {}, {}, std::string(line)});
        } else if (line.empty() || line.front() == ';' || line.front() == '#' || equals == std::string_view::npos) {
            lines_.push_back({section, {}, {}, std::string(line)});
        } else {
            lines_.push_back({section, std::string(trimmed(line.substr(0, equals))), std::string(trimmed(line.substr(equals + 1))), {}});
        }
    }
}

SettingsFile::Line *SettingsFile::find(std::string_view section, std::string_view name)
{
    for (Line &l : lines_)
        if (!l.name.empty() && same_letters(l.name, name) && same_letters(l.section, section)) return &l;
    return nullptr;
}

std::optional<std::string> SettingsFile::value(std::string_view section, std::string_view name)
{
    const Line *l = find(section, name);
    return l ? std::optional(l->value) : std::nullopt;
}

std::string SettingsFile::text(std::string_view section, std::string_view name, std::string_view otherwise)
{
    if (const auto v = value(section, name)) return *v;
    set(section, name, otherwise);
    return std::string(otherwise);
}
double SettingsFile::number(std::string_view section, std::string_view name, double otherwise)
{
    const auto v = value(section, name);
    if (!v) set(section, name, otherwise);
    return v ? parsed(*v).value_or(otherwise) : otherwise;
}
int SettingsFile::whole(std::string_view section, std::string_view name, int otherwise)
{
    const auto v = value(section, name);
    if (!v) set(section, name, otherwise);
    return v ? static_cast<int>(parsed(*v).value_or(otherwise)) : otherwise;
}
bool SettingsFile::flag(std::string_view section, std::string_view name, bool otherwise)
{
    const auto v = value(section, name);
    if (!v) set(section, name, otherwise);
    if (!v) return otherwise;
    for (std::string_view yes : {"on", "1", "yes", "true"})
        if (same_letters(*v, yes)) return true;
    for (std::string_view no : {"off", "0", "no", "false"})
        if (same_letters(*v, no)) return false;
    return otherwise;
}

void SettingsFile::set(std::string_view section, std::string_view name, std::string_view value)
{
    if (Line *l = find(section, name)) {
        changed_ = changed_ || l->value != value;
        l->value = value;
        return;
    }
    changed_ = true;
    const Line added{std::string(section), std::string(name), std::string(value), {}};
    // after the last setting of its section, else a new section at the end
    const auto last = std::find_if(lines_.rbegin(), lines_.rend(), [&](const Line &l) { return same_letters(l.section, section) && (!l.name.empty() || l.text.starts_with('[')); });
    if (last != lines_.rend()) {
        lines_.insert(last.base(), added);
        return;
    }
    if (!lines_.empty()) lines_.push_back({std::string(section), {}, {}, {}});
    lines_.push_back({std::string(section), {}, {}, std::format("[{}]", section)});
    lines_.push_back(added);
}
void SettingsFile::set(std::string_view section, std::string_view name, double value) { set(section, name, std::string_view(std::format("{}", value))); }
void SettingsFile::set(std::string_view section, std::string_view name, int value) { set(section, name, std::string_view(std::format("{}", value))); }
void SettingsFile::set(std::string_view section, std::string_view name, bool value) { set(section, name, std::string_view(value ? "On" : "Off")); }

bool SettingsFile::save()
{
    if (!changed_) return true;
    std::string text;
    for (const Line &l : lines_) text += l.name.empty() ? l.text + "\r\n" : std::format("{} = {}\r\n", l.name, l.value);
    if (!core::write_file(file_, std::as_bytes(std::span(text)))) return false;
    changed_ = false;
    return true;
}

} // namespace platform
