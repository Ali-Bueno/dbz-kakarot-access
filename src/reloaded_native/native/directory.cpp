#include "ui.h"

#include <algorithm>

namespace kakarot::native {
namespace {

struct Route {
    std::string_view widget;
    UiRoot root;
    std::array<std::string_view, 3> members;
};

// Native owner paths traced for the Original and HD menu implementations.
// A screen may have more than one owner depending on the route into its menu.
constexpr Route routes[]{
    {"AT_UIFieldTalkFree", UiRoot::Field, {"FieldTalkFree"}},
    {"AT_UIMgameFishing", UiRoot::Field, {"MiniGameFishing"}},
    {"AT_UIMiniGamePop", UiRoot::Field, {"MiniGamePop"}},
    {"AT_UIMiniGameRace", UiRoot::Hud, {"UIMiniGameManager", "UIMiniGameRace"}},
    {"AT_UIMiniMapRadar", UiRoot::Field, {"MapMng", "MinimapIns"}},
    {"AT_UIQteMashAlert", UiRoot::Battle, {"QteMash", "WL_Alert"}},
    {"AT_UIQuestMainStart", UiRoot::Field, {"QuestMainStart"}},
    {"AT_UIQuestRetry", UiRoot::GameMode, {"QuestRetryManager", "MenuManager", "UIEpisodeMenu"}},
    {"AT_UIStartChar", UiRoot::MenuManager, {"m_xCharacterMenu", "MenuUI"}},
    {"AT_UIStartDragonBallMenu", UiRoot::MenuManager, {"m_xDragonBallMenu", "DragonBallMenuUI"}},
    {"AT_UIStartParty", UiRoot::MenuManager, {"m_xPartyMenu", "MenuUI"}},
    {"AT_UIStartParty", UiRoot::MenuManager, {"m_xPartyMenu", "StartPartyMenu"}},
    {"AT_UIStartSaveLoad", UiRoot::MenuManager, {"m_xSaveMenu", "m_UIStartSaveLoad"}},
    {"AT_UIStartSaveLoad", UiRoot::MenuManager, {"m_xLoadMenu", "m_UIStartSaveLoad"}},
    {"AT_UIStartSaveLoad", UiRoot::Title, {"TitleLoadMenuComponent", "m_xLoadMenu", "m_UIStartSaveLoad"}},
    {"AT_UIStartStatus", UiRoot::MenuManager, {"m_xStatusMenu", "MenuUI"}},
    {"AT_UIStartTips", UiRoot::MenuManager, {"m_xTipsMenu", "m_UIStartTips"}},
    {"AT_UIStartTips", UiRoot::Hud, {"UIPause", "UIStartTips"}},
    {"AT_UIXcmnAgreement", UiRoot::Title, {"UIGameTitleWidget", "ActorTitle", "AgreementDialog"}},
    {"AT_UIXcmnAgreement", UiRoot::MenuManager, {"m_xOptionMenu", "m_UIStartOption", "AgreementDialog"}},
    {"Battle_Hud_E_Main_C", UiRoot::Battle, {"BattleHudEnemy"}},
    {"Battle_Hud_P_Main_C", UiRoot::Battle, {"BattleHudPlayer"}},
    {"Battle_Result_C", UiRoot::Battle, {"BattleResult"}},
    {"Battle_Tips_Tutorial_C", UiRoot::Field, {"BattleTipsTutorial"}},
    {"Field_Memory_C", UiRoot::Field, {"FieldMemory"}},
    {"Field_Navi_Win_C", UiRoot::Field, {"FieldNaviWin"}},
    {"Gameover_C", UiRoot::Field, {"Gameover"}},
    {"Gametitle_C", UiRoot::Title, {"UIGameTitleWidget"}},
    {"Loading_C", UiRoot::GameInstance, {"LoadingScreen"}},
    {"Map_M_C", UiRoot::Field, {"MapMng", "AreamapIns"}},
    {"Map_World_C", UiRoot::Field, {"MapWorld"}},
    {"Mgame_Top_C", UiRoot::Field, {"MiniGameTop"}},
    {"Quest_Main_Clear_C", UiRoot::Field, {"QuestMainClear"}},
    {"Quest_Navi_C", UiRoot::Field, {"QuestNavigation"}},
    {"Quest_Sub_C", UiRoot::Field, {"QuestSub"}},
    {"Shop_Cmn_C", UiRoot::Field, {"ShopCommon"}},
    {"Shop_Cook_C", UiRoot::Field, {"CookingMenu"}},
    {"Shop_Develop_Custom_C", UiRoot::GameMode, {"MechaDevManager", "MenuManager", "UIShopDevelopCustom"}},
    {"Shop_Develop_Dev_C", UiRoot::GameMode, {"MechaDevManager", "MenuManager", "UIShopDevelop"}},
    {"Shop_Develop_Result_C", UiRoot::GameMode, {"MechaDevManager", "MenuManager", "UIShopDevelopResult"}},
    {"Shop_Info_C", UiRoot::Field, {"ShopInfo"}},
    {"Shop_Top01_C", UiRoot::Field, {"ShopTop01"}},
    {"Shop_Top_C", UiRoot::Field, {"ShopTop"}},
    {"Shop_Top_C", UiRoot::Field, {"CookingMenu", "WL_CookingTop"}},
    {"Shop_Top_C", UiRoot::GameMode, {"MechaDevManager", "MenuManager", "UIShopTop"}},
    {"Shop_Top_C", UiRoot::GameMode, {"QuestRetryManager", "MenuManager", "UIChapterMenu"}},
    {"Shop_Top_C", UiRoot::SuperTraining, {"ShopTop"}},
    {"Shop_Training00_C", UiRoot::Field, {"ShopTraining00"}},
    {"Shop_Training01_C", UiRoot::Field, {"ShopTraining01"}},
    {"Shop_Training02_C", UiRoot::Field, {"ShopTraining02"}},
    {"Shop_Training03_C", UiRoot::Field, {"ShopTraining03"}},
    {"Shop_Training04_C", UiRoot::Field, {"ShopTraining04"}},
    {"Shop_Training05_C", UiRoot::Field, {"ShopTraining05"}},
    {"Shop_Training_C", UiRoot::Field, {"ShopTraining"}},
    {"Start_Commu_Detail_C", UiRoot::Field, {"CommunityDetail"}},
    {"Start_DLC_C", UiRoot::MenuManager, {"m_xDlcMenu", "m_UIStartDlc"}},
    {"Start_Item_C", UiRoot::MenuManager, {"m_xItemInventoryMenu", "ItemMenu"}},
    {"Start_Item_Customize_C", UiRoot::MenuManager, {"m_xItemInventoryMenu", "ItemPalette"}},
    {"Start_Option_C", UiRoot::MenuManager, {"m_xOptionMenu", "m_UIStartOption"}},
    {"Start_Option_C", UiRoot::Title, {"TitleOptionMenuComponent", "m_xOptionMenu", "m_UIStartOption"}},
    {"Start_Quest_C", UiRoot::MenuManager, {"m_xQuestMenu", "m_UIStartQuest"}},
    {"Start_Save_Load_C", UiRoot::MenuManager, {"m_xSaveMenu", "m_UIStartSaveLoad"}},
    {"Start_Save_Load_C", UiRoot::MenuManager, {"m_xLoadMenu", "m_UIStartSaveLoad"}},
    {"Start_Save_Load_C", UiRoot::Title, {"TitleLoadMenuComponent", "m_xLoadMenu", "m_UIStartSaveLoad"}},
    {"Start_Skillcustom_C", UiRoot::MenuManager, {"m_xStartSkillCustomize", "SkillCustomize"}},
    {"Start_Skillcustom_C", UiRoot::MenuManager, {"m_xPartyMenu", "SkillCustomize"}},
    {"Start_Skillcustom_C", UiRoot::SuperTraining, {"SkillCustomize"}},
    {"Start_Skilltree_C", UiRoot::MenuManager, {"m_xStartSkillTreeMenu", "SkillTreeMenu"}},
    {"Start_Skilltree_C", UiRoot::MenuManager, {"m_xPartyMenu", "SkillTreeMenu"}},
    {"Start_Skilltree_C", UiRoot::SuperTraining, {"SkillTreeMenu"}},
    {"Start_Top_C", UiRoot::MenuManager, {"m_xRootMenu", "m_UIStartTop"}},
    {"Start_Top_C", UiRoot::Field, {"StartTop"}},
    {"Tips_C", UiRoot::Field, {"Tips"}},
    {"Tips_C", UiRoot::MenuManager, {"m_xTipsMenu", "m_UITips"}},
    {"Tips_C", UiRoot::Hud, {"UIPause", "UITips"}},
    {"Xcmn_Pause_C", UiRoot::Hud, {"UIPause"}},
    {"Xcmn_Win00_C", UiRoot::Windows, {"SystemWindowCore"}},
    {"Xcmn_Win01_C", UiRoot::Windows, {"GameWindowCore"}},
    {"Xcmn_Win02_C", UiRoot::Windows, {"NumberWindowCore"}},
};

}

const std::vector<ObjectRef>& UnrealUi::roots(UiRoot id)
{
    static const std::vector<ObjectRef> none;
    const auto index = static_cast<unsigned>(id);
    if (index >= roots_.size()) return none;
    auto& cache = roots_[index];
    auto& result = cache.owners;
    if (cache.known) return result;
    cache.known = true;
    result.clear();
    const auto put = [&](const ObjectRef& object) {
        if (live(object)) result.push_back(object);
    };
    const auto world_instances = [&](std::string_view name) {
        auto instances = engine_.instances(name);
        std::erase_if(instances, [this](const ObjectRef& object) { return !engine_.world_for(object); });
        return instances;
    };
    switch (id) {
    case UiRoot::MenuManager:
        result = world_instances("MenuManager");
        break;
    case UiRoot::GameInstance:
        put(engine_.game_instance());
        break;
    case UiRoot::Title:
        result = world_instances("ATTitleLevelScriptActor");
        break;
    case UiRoot::Hud:
        for (const auto& controller : world_instances("PlayerController")) {
            const auto hud = child(controller, "MyHUD");
            if (child(hud, "UIFieldManager")) put(hud);
        }
        break;
    case UiRoot::Field:
    case UiRoot::Battle:
        for (const auto& hud : roots(UiRoot::Hud))
            put(child(hud, id == UiRoot::Field ? "UIFieldManager" : "UIBattleManager"));
        break;
    case UiRoot::GameMode:
        for (const auto& menu : roots(UiRoot::MenuManager)) {
            if (const auto object = engine_.inspect(menu)) put(capture(object->outer));
        }
        break;
    case UiRoot::SuperTraining:
        result = world_instances("SuperTrainingComponent");
        break;
    case UiRoot::Windows:
        for (const auto& instance : roots(UiRoot::GameInstance)) put(child(instance, "WindowManager"));
        break;
    case UiRoot::Count:
        break;
    }
    return result;
}

ObjectRef UnrealUi::root(UiRoot id)
{
    for (const auto& owner : roots(id)) {
        if (live(owner)) return owner;
    }
    return {};
}

std::vector<ObjectRef> UnrealUi::instances(std::string_view name)
{
    const auto begin = std::lower_bound(std::begin(routes), std::end(routes), name,
        [](const Route& route, std::string_view key) { return route.widget < key; });
    std::vector<ObjectRef> result;
    for (auto route = begin; route != std::end(routes) && route->widget == name; ++route) {
        for (auto owner : roots(route->root)) {
            for (const auto member : route->members) {
                if (member.empty() || !owner) break;
                owner = child(owner, member);
            }
            if (owner && std::find(result.begin(), result.end(), owner) == result.end())
                result.push_back(owner);
        }
    }
    // Alternate Blueprint flows can omit a manager field. Use the native
    // class index for them and let the adapter verify its visible state.
    if (result.empty()) return engine_.instances(name);
    return result;
}

}
