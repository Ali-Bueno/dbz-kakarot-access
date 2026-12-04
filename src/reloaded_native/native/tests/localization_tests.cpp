#include "../localization.h"
#include "../settings.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using kakarot::native::Language;
using kakarot::native::Settings;

void require(bool condition, const char* failure)
{
    if (!condition) throw std::runtime_error(failure);
}

struct Fixtures {
    fs::path directory = fs::temp_directory_path() /
        ("kakarot-localization-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));

    Fixtures()
    {
        require(fs::create_directory(directory), "could not create the test directory");
    }

    ~Fixtures()
    {
        std::error_code error;
        fs::remove_all(directory, error);
    }
};

void write(const fs::path& path, std::string_view contents)
{
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << contents;
    file.close();
    require(static_cast<bool>(file), "could not write a test fixture");
}

std::string read(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

void game_languages(const fs::path& shipped)
{
    Language language;
    require(language.load(shipped, "DataTable /Game/Message/PLAT_W/es_MX/messageData.messageData"),
            "could not load the Spanish overlay for the native Mexican Spanish locale");
    require(language.text("ad_C01_010_S030_MOV_6780") == "Milk se despide con la mano.",
            "the game locale did not apply the Latin American Spanish overlay");
    require(language.key("SpaceBar") == "barra espaciadora",
            "the packaged Spanish overlay lost a built-in keyboard binding");
    require(language.button("Up") == "cruceta arriba" && language.key("Up") == "flecha arriba",
            "keyboard arrows and D-pad directions must be localized separately");
    require(language.start_list(14) == "Contenido descargable",
            "the Start menu does not resolve its DLC ID");
    require(language.header(37) == "Viaje rápido" && language.section("Fast_Travel") == "Viaje rápido",
            "the native header ID and texture token disagree");
    require(language.header(36).empty() && language.start_list(37).empty(),
            "unmapped header or Start menu ID produced a guessed title");
    require(language.language_name("ja") == "日本語 (ja)" &&
            language.language_name("es_mx") == "Español latino (es_mx)" &&
            language.language_name("auto") == "automático, idioma del juego",
            "the settings language labels lost an endonym or localized automatic mode");

    require(language.load(shipped, "fr-FR"), "could not load a regional locale");
    require(language.button("A") == "Bouton A" && language.key("SpaceBar") == "space bar",
            "overlays without a built-in table should still speak known English keys");
    require(language.load(shipped, "auto") && language.code() == "en",
            "auto must have English strings before the game's locale is available");
}

void edited_language_files(const fs::path& overlays)
{
    write(overlays / "en.txt",
          "\xef\xbb\xbf" "new_phrase = fallback = text # visible\r\n"
          "main_menu = custom English title\n"
          "keyhelp.Btn_L1 = custom English shoulder\n");
    write(overlays / "es.txt",
          "  # comment\r\n"
          "new_phrase = \\splaced\\nnext\\s\r\n"
          "empty_phrase =   \r\n"
          "header.invalid = ignore\r\n"
          "header.037 = edited header\r\n"
          "buttons.Modded = new binding\r\n"
          "button_fallback = %s at 100%%\r\n");
    write(overlays / "fr.txt", "reader_on = active\n");
    write(overlays / "sv.txt", "main_menu = Huvudmeny\n");

    Language language;
    require(language.load(overlays, "ES_es"), "could not load edited Spanish");
    require(language.text("new_phrase") == " placed\nnext " && language.text("empty_phrase").empty(),
            "editable spacing, line breaks, or blank translations were lost");
    require(language.header(37) == "edited header" && language.button("Modded") == "new binding",
            "invalid numeric keys or dotted keys prevented reading a later override");
    require(language.button("R4") == "R4 at 100%", "the controller fallback did not substitute a token safely");
    require(language.text("main_menu") == "Menú principal",
            "English overrides took priority over built-in Spanish phrases");
    require(language.section("Future_Section") == "Future Section" &&
            language.key("W") == "W" && language.key("").empty() && language.keyhelp("unknown").empty(),
            "unmapped section, key, or glyph behavior changed");

    require(language.load(overlays, "es-MX") && language.header(37) == "edited header",
            "a missing regional file should fall back to the editable Spanish file");
    write(overlays / "es_mx.txt", "new_phrase = texto mexicano\n");
    require(language.load(overlays, "es-MX") && language.text("new_phrase") == "texto mexicano" &&
            language.header(37) == "edited header",
            "the regional file should override matching keys and keep other base Spanish phrases");

    require(language.load(overlays, "fr"), "could not load the test French overlay");
    require(language.text("new_phrase") == "fallback = text # visible",
            "the editable English file did not provide a new untranslated phrase");
    require(language.keyhelp("Btn_L1") == "L1", "glyphs should use their original built-in English fallback");
    require(language.text("missing_phrase") == "missing_phrase", "an unknown phrase lost its key fallback");

    require(language.load(overlays, "/Game/Message/PLAT_W/sv_SE/messageData.messageData") &&
            language.code() == "sv" && language.text("main_menu") == "Huvudmeny",
            "a future native game locale could not use its editable language file");

    require(!language.load(overlays / "missing", "en"), "a missing overlay reported that it was read");
    require(language.text("main_menu") == "Main menu" && language.start_list(2) == "Items",
            "the reader lost built-in English after removing the editable language file");
}

void config_migration(const fs::path& data)
{
    const auto config = data / "config.txt";
    const std::string original =
        "\xef\xbb\xbf" "# User preferences\r\n"
        "audio_cues = O F F\r\n"
        "cue_volume = +47.5\r\n"
        "audio_descriptions = No\r\n"
        "radar_autotrack = false\r\n"
        "braille = ON\r\n"
        "language = ES_MX\r\n"
        "unknown = keep until a setting is changed\r\n";
    write(config, original);

    Settings settings;
    require(settings.load(data), "could not load the existing UserData config");
    require(!settings.cues_enabled() && !settings.descriptions_enabled() && !settings.autotrack_enabled(),
            "existing boolean aliases were not preserved");
    require(settings.cue_volume() == 48 && settings.cue_gain() == 0.48,
            "legacy percentage rounding did not survive the port");
    require(settings.braille() == "on" && settings.language() == "es_mx",
            "existing braille or language settings were reset");
    require(read(config) == original, "loading an existing config rewrote the user's file");

    require(!settings.set("unknown", "off"), "an unsupported config key was accepted");
    require(settings.set("cue_volume", "-10") && settings.cue_volume() == 0,
            "the config menu should clamp percentages before saving");
    require(settings.set("language", "unsupported") && settings.language() == "auto",
            "an invalid language did not use automatic mode");
    require(settings.set("braille", "off"), "could not save braille mode");

    Settings reloaded;
    require(reloaded.load(data) && reloaded.cue_volume() == 0 && reloaded.language() == "auto" &&
            reloaded.braille() == "off" && !reloaded.cues_enabled() && !reloaded.descriptions_enabled() &&
            !reloaded.autotrack_enabled(),
            "a new settings instance did not retain the saved options");
    require(read(config).find("braille = off") != std::string::npos,
            "the saved configuration no longer uses editable key-value lines");
}

void config_creation_and_failure(const fs::path& data)
{
    Settings settings;
    require(settings.load(data), "could not initialize a missing UserData config");
    require(settings.cue_volume() == 100 && settings.cues_enabled() && settings.descriptions_enabled() &&
            settings.autotrack_enabled() && settings.braille() == "auto" && settings.language() == "auto",
            "new settings differ from the legacy defaults");
    require(read(data / "config.txt").find("# KakarotAccess configuration.") != std::string::npos,
            "a missing config did not get an editable template");

    const auto obstructed = data / "obstructed";
    fs::create_directories(obstructed / "config.txt");
    Settings blocked;
    require(!blocked.load(obstructed) && !blocked.set("audio_cues", "off") && blocked.cues_enabled(),
            "a failed write changed the committed runtime settings");
    require(fs::is_directory(obstructed / "config.txt"),
            "persistent settings replaced an existing directory");

    require(!settings.load(obstructed) && settings.set("cue_volume", "0x2a") &&
            settings.cue_volume() == 42 &&
            read(data / "config.txt").find("cue_volume = 42") != std::string::npos,
            "a failed reload discarded the previously writable configuration");
}
}

int main(int argc, char** argv)
{
    try {
        require(argc == 2, "provide the directory with the shipped language files");
        Fixtures fixtures;
        game_languages(argv[1]);
        edited_language_files(fixtures.directory / "languages");
        config_migration(fixtures.directory / "UserData");
        config_creation_and_failure(fixtures.directory / "new-UserData");
        std::cout << "Native localization and settings tests passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
