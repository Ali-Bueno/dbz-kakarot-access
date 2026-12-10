#include "emblem_names.h"

#include <algorithm>

namespace kakarot::native {
namespace {

struct Portrait {
    std::string_view code;
    std::string_view message;
    std::string_view name;
};

// Portrait codes from the game's Charicon_Ev textures, each checked against its picture, with the
// name id the game gives that emblem (Community/SoulEmblemCharacter). A five-character code names
// one outfit and wins over the three-character code of the character.
// See reference/dbz-kakarot/notes/dbz-kakarot-soul-emblem-names.md.
constexpr Portrait portraits[] = {
    {"Gok", "Cpl001A", "Goku"}, {"Ghn", "Cpl002A", "Gohan"}, {"Ghn19", "COMM_Cpl002E", "Gohan (Future)"},
    {"Ghn20", "COMM_Cpl002E", "Gohan (Future)"}, {"Gtn", "Cpl036A", "Goten"}, {"Vgt", "Cpl003A", "Vegeta"},
    {"Trk", "Cpl028A", "Trunks"}, {"Trk00", "Cpl028B", "Trunks (Kid)"}, {"Trk01", "Cpl028B", "Trunks (Kid)"},
    {"Trk07", "COMM_Cpl028C", "Trunks (Preteen)"}, {"Trk08", "COMM_Cpl028C", "Trunks (Preteen)"},
    {"Trk09", "COMM_Cpl028C", "Trunks (Preteen)"},
    {"Pcl", "Cpl011A", "Piccolo"}, {"Krr", "Cpl006A", "Krillin"}, {"Ymc", "Cpl007A", "Yamcha"},
    {"Tsh", "Cpl008A", "Tien"}, {"Coz", "Cpl010A", "Chiaotzu"}, {"Yjr", "Cpl009A", "Yajirobe"},
    {"Chi", "Npc026A", "Chi-Chi"}, {"Brm", "Npc004A", "Bulma"}, {"Brf", "Npc011A", "Doctor Briefs"},
    {"Vdl", "Npc018A", "Videl"}, {"Mst", "Npc003B", "Mr. Satan"}, {"Bee", "Npc027A", "Puppy"},
    {"Mrs", "Npc007A", "Master Roshi"}, {"Msn", "Npc045A", "Master Shen"}, {"Kme", "Npc008A", "Turtle"},
    {"Oln", "Npc005A", "Oolong"}, {"Par", "Npc006A", "Puar"}, {"Lnc", "Npc031A", "Launch"},
    {"Cdv", "Npc030A", "Ox King"}, {"Fbb", "Npc013A", "Baba"}, {"Nam", "Npc032A", "Nam"},
    {"Bra", "Npc033A", "Bora"}, {"Upa", "Npc034A", "Upa"}, {"Sno", "Npc042A", "Suno"},
    {"Mrn", "Npc038A", "Marron"}, {"Wta", "Npc019B", "World Tournament Announcer"},
    {"Plf", "Npc023A", "Pilaf"}, {"Shu", "Npc024A", "Shu"}, {"Mai", "Npc025A", "Mai"},
    {"Tpp", "Npc044A", "Mercenary Tao"}, {"Arl", "Npc035A", "Arale-chan"}, {"Snb", "Npc036A", "Senbei"},
    {"Gac", "Npc037A", "Gatchan"}, {"Krn", "Npc010A", "Korin"}, {"God", "Npc009A", "Kami"},
    {"Mpp", "Npc012A", "Mr. Popo"}, {"Dnd", "Npc016A", "Dende"}, {"Nil", "Cpl020A", "Nail"},
    {"Geg", "Npc017A", "Guru"}, {"Kki", "Npc014A", "King Kai"}, {"Bbl", "Npc015A", "Bubbles"},
    {"Kym", "Npc043A", "King Yemma"}, {"Kbt", "Npc020A", "Kibito"}, {"Kbk", {}, "Kibito Kai"},
    {"Wkg", "Npc021A", "Supreme Kai"}, {"Okg", "Npc022A", "Elder Kai"}, {"Brs", "Cpl069A", "Beerus"},
    {"Wis", "Cpl070A", "Whis"}, {"Srn", "Npc001A", "Shenron"}, {"Prg", "Npc002A", "Porunga"},
    {"Rdt", "Cpl012A", "Raditz"}, {"Npa", "Cpl013A", "Nappa"}, {"Sbm", "Cpl014A", "Saibaman"},
    {"Gny", "Cpl025A", "Captain Ginyu"}, {"Rcm", "Cpl021A", "Recoome"}, {"Brt", "Cpl022A", "Burter"},
    {"Jes", "Cpl023A", "Jeice"}, {"Gld", "Cpl024A", "Guldo"}, {"Bnw", "Cpl071A", "Bonyu"},
    {"Cui", "Cpl017A", "Cui"}, {"Ddr", "Cpl018A", "Dodoria"}, {"Zbn", "Cpl019A", "Zarbon"},
    {"Apr", "Cpl004A", "Appule"}, {"Frz", "Cpl005A", "Frieza"}, {"Mfr", {}, "Mecha Frieza"},
    {"Kcl", "Cpl026A", "King Cold"}, {"A08", "Npc047A_Full", "Android 8"},
    {"A16", "Cpl033A", "Android 16"}, {"A17", "Cpl031A", "Android 17"}, {"A18", "Cpl032A", "Android 18"},
    {"A19", "Cpl029A", "Android 19"}, {"A20", "Cpl030A", "Android 20"}, {"A21", {}, "Android 21"},
    {"Cel", "Cpl034A", "Cell"}, {"Cej", "Cpl035A", "Cell Jr."}, {"Ers", {}, "Erasa"},
    {"Spp", "Npc028A", "Spopovich"}, {"Ymu", "Npc029A", "Yamu"}, {"Pui", "Cpl039A", "Pui Pui"},
    {"Ykn", "Cpl040A", "Yakon"}, {"Dbl", "Cpl038A", "Dabura"}, {"Bbd", "Cpl037A", "Babidi"},
    {"Mbo", "Cpl041A", "Majin Buu"}, {"Mbo04", "Cpl041E", "Kid Buu"}, {"Bzt", {}, "Vegito"},
    // Downloadable episodes.
    {"P0000", "Cpl027A", "Bardock"}, {"P0001", "Cpl027A", "Bardock"}, {"P0002", "Cpl027A", "Bardock"},
    {"P0003", "Cpl027A", "Bardock"}, {"P0004", "Cpl027A", "Bardock"},
    {"P0100", "Comm_Cpl003C_Name", "Prince Vegeta"}, {"N0000", "Cpl079A", "Tora"},
    {"N0100", "Cpl078A", "Fasha"}, {"N0200", "Cpl080A", "Borgos"}, {"N0300", "Cpl081A", "Shugesh"},
    {"N0400", "Npc095A", "Gohan"}, {"N0500", "Comm_Cpl013B_Name", "Nappa (Alone Against Fate Saga)"},
    {"P0301", "Comm_Cpl001B_Name", "Goku (The 23rd World Tournament Saga)"},
    {"P0302", "Comm_Cpl001B_Name", "Goku (The 23rd World Tournament Saga)"},
    {"P0303", "Comm_Cpl001B_Name", "Goku (The 23rd World Tournament Saga)"},
    {"P0304", "Comm_Cpl001B_Name", "Goku (The 23rd World Tournament Saga)"},
    {"P0400", "Cpl098A", "Demon King Piccolo"}, {"P0500", "Cpl011B", "Junior"},
    {"P0501", "Cpl011B", "Junior"}, {"P0502", "Cpl011B", "Junior"},
    {"P1000", "Npc104A", "Hero"}, {"P1100", "Comm_Cpl101A_Name", "Mercenary Tao (The 23rd World Tournament Saga)"},
    {"P0305", "Comm_Cpl001E_Name", "Goku (Goku's Next Journey)"},
    {"P2600", "Comm_Cpl002H_Name", "Gohan (Goku's Next Journey)"},
    {"P2200", "Comm_Cpl003E_Name", "Vegeta (Goku's Next Journey)"},
    {"P0902", "Comm_Cpl006C_Name", "Krillin (Goku's Next Journey)"},
    {"P0903", "Comm_Cpl006C_Name", "Krillin (Goku's Next Journey)"},
    {"P2400", "Comm_Cpl028F_Name", "Trunks (Goku's Next Journey)"},
    {"P2900", "Comm_Cpl032C_Name", "Android 18 (Goku's Next Journey)"},
    {"P1900", "Comm_Cpl036B_Name", "Goten (Goku's Next Journey)"},
    {"P3100", "Comm_Npc003B_Name", "Mr. Satan (Goku's Next Journey)"},
    {"P1402", "Comm_Npc004D_Name", "Bulma (Goku's Next Journey)"},
    {"P2700", "Comm_Npc018B_Name", "Videl (Goku's Next Journey)"},
    {"P0602", "Comm_Npc026D_Name", "Chi-Chi (Goku's Next Journey)"},
    {"P3000", "Comm_Npc038B_Name", "Marron (Goku's Next Journey)"},
    {"P1800", "Cpl105A", "Pan"}, {"P2000", "Cpl106A", "Uub"}, {"P2100", "Cpl107A", "Wild Tiger"},
    {"P2800", "Npc130A", "Bulla"}, {"P0307", "Comm_Cpl001G_Name", "Son Goku (Mini)"},
    {"P0308", "Comm_Cpl003F_Name", "Vegeta (Mini)"}, {"P3200", "Comm_Cpl076B_Name", "Supreme Kai (Mini)"},
    {"P3300", "Cpl108A", "Glorio"}, {"P3400", "Npc133A", "Panzy"},
    {"P3500", "Cpl109A", "Tamagami Number Three"}, {"P3600", "Npc134A", "King Kadan"},
    {"P4000", "Veh049", "Sir Warp"}, {"P4100", "Comm_Cpl011E_Name", "Piccolo (Mini)"},
    {"P4200", "Cpl121A", "Majin Duu"}, {"P4300", "Cpl123A", "Majin Kuu"},
    {"P4400", "Comm_Npc004E_Name", "Bulma (Mini)"}, {"P4500", "Npc135A", "King Gomah"},
    {"P4600", "Npc136A", "Degesu"}, {"P4700", "Npc137A", "Neva"}, {"P4800", "Npc138A", "Dr. Arinsu"},
    {"P4900", "Npc139A", "Hybis"}, {"P5000", "Npc140A", "Marba"},
    {"P5100", "Comm_Npc016D_Name", "Dende (Adventure Through The Demon Realm PART 2 Arc)"},
};

const Portrait* find(std::string_view code)
{
    const auto found = std::ranges::find(portraits, code, &Portrait::code);
    return found == std::end(portraits) ? nullptr : found;
}

}

EmblemName emblem_name(std::string_view path)
{
    constexpr std::size_t character = 3, outfit = 5;
    const auto folder = path.find("/Charicon_");
    if (folder == std::string_view::npos) return {};
    const auto slash = path.find('/', folder + 1);
    if (slash == std::string_view::npos) return {};
    const auto start = path.find('_', slash + 1);
    if (start == std::string_view::npos) return {};
    const auto code = path.substr(start + 1, outfit);
    const auto* portrait = code.size() == outfit ? find(code) : nullptr;
    if (!portrait) portrait = find(code.substr(0, character));
    if (portrait) return {portrait->message, std::string(portrait->name)};
    return {{}, std::string(code.substr(0, code.find('_')))};
}

}
