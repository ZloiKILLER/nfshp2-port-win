// The one settings file (speed2.ini): sections of name = value, in the order they were in, comments kept. No other switches exist:
// nothing is read from the environment.
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace platform {

class SettingsFile {
public:
    explicit SettingsFile(std::filesystem::path file);  // reads it; one that is not there is empty
    ~SettingsFile() = default;

    // The value, or `otherwise` when there is none or it does not read as one. A missing one is written at the next save, so the file
    // shows all there is to set.
    std::string text(std::string_view section, std::string_view name, std::string_view otherwise);
    double number(std::string_view section, std::string_view name, double otherwise);
    int whole(std::string_view section, std::string_view name, int otherwise);
    bool flag(std::string_view section, std::string_view name, bool otherwise);         // On / Off, also 1 / 0, yes / no, true / false

    void set(std::string_view section, std::string_view name, std::string_view value);
    void set(std::string_view section, std::string_view name, const char *value) { set(section, name, std::string_view(value)); }
    void set(std::string_view section, std::string_view name, double value);
    void set(std::string_view section, std::string_view name, int value);
    void set(std::string_view section, std::string_view name, bool value);

    bool changed() const { return changed_; }
    bool save();                                        // if changed

private:
    struct Line {
        std::string section, name, value;               // name empty: `text` is a comment or a blank
        std::string text;
    };
    Line *find(std::string_view section, std::string_view name);
    std::optional<std::string> value(std::string_view section, std::string_view name);

    std::filesystem::path file_;
    std::vector<Line> lines_;
    bool changed_ = false;
};

} // namespace platform
