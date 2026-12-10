#include "localization.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <sstream>
#include <utility>

namespace kakarot::native {
namespace {

using Dictionary = std::unordered_map<std::string, std::string>;
constexpr std::string_view whitespace = " \t\r\n\v\f";
constexpr std::string_view utf8_bom = "\xef\xbb\xbf";
constexpr std::string_view english = "en";
constexpr std::string_view spanish = "es";
constexpr std::string_view latin_american_spanish = "es_mx";

// Header asset tokens, indexed by EXCmnHeaderFontType. ID 36 is unmapped.
constexpr auto section_tokens = std::to_array<std::string_view>({
    "Commu", "Commuboard", "Item", "Opt", "Save", "Soulbadge", "Storyresult",
    "MainMenu", "World", "Char", "Customize", "Develop", "Powerup", "Cooking",
    "Skilltree", "Skillset", "Quest", "Tips", "Load", "Db", "Shop", "Areamap",
    "Minigame_Race", "Minigame_BaseBall", "Party", "Commuquest", "System",
    "Shop_Info", "Past_Quests", "Mealtime", "Shop_Food", "Shop_Material",
    "Shop_Trade", "Learning", "Trai", "DLC", "", "Fast_Travel",
});

constexpr auto language_names = std::to_array<std::string_view>({
    "", "English", "Español", "Español latino", "Français", "Deutsch", "Italiano", "Português",
    "Русский", "Polski", "日本語", "한국어", "中文", "العربية", "ไทย",
});
static_assert(language_names.size() == language_codes.size());

// The base tables cover the original offline fallback, including keyboard
// bindings absent from the editable language files. Files take precedence.
constexpr std::string_view english_defaults = R"language(
agreement_doc_eula = License agreement
agreement_doc_fmt = document %d
agreement_doc_kpi = Data analysis
agreement_doc_privacy = Privacy policy
agreement_page_fmt = page %d of %d
agreement_screen = Privacy agreement. The document is shown as an image and its text cannot be read by the screen reader
animal_rare_fmt = %s (rare)
animal_type_1 = flying dragon
animal_type_2 = deer
animal_type_3 = chicken
animal_type_4 = migratory bird
animal_type_5 = small bird
animal_type_6 = dinosaur
animal_type_7 = wolf
animal_type_8 = dog
animal_type_9 = small dinosaur
assault_drone_count = Drones: %s
board_edge = No more panels that way
board_free = free
board_hint = %d panels. Press confirm on an empty panel to open Soul Emblems and set one. The d-pad jumps between panels.
board_holding = Emblem in hand. Pick a panel with the d-pad or the cursor and confirm to place it
board_socket = panel %d of %d
btn_cancel = Cancel
btn_decide = Confirm
button_fallback = %s button
buttons.A = A button
buttons.B = B button
buttons.Back = Select button
buttons.Down = d-pad down
buttons.L3 = left stick click
buttons.LB = LB button
buttons.LT = LT trigger
buttons.Left = d-pad left
buttons.R3 = right stick click
buttons.RB = RB button
buttons.RT = RT trigger
buttons.Right = d-pad right
buttons.Start = Start button
buttons.Up = d-pad up
buttons.X = X button
buttons.Y = Y button
cat_animal = animal
cat_bonfire = cooking campfire
cat_chest_plural = Chests
cat_collect = gathering point
cook_unknown = recipe not learned yet
cat_companion = companion
cat_cooking_shop = cooking shop
cat_course_teacher = cooking teacher
cat_develop = development lab
cat_dmedal = D Medal
cat_dmedal_plural = D Medals
cat_dragonball = Dragon Ball
cat_drone = drone
cat_drone_area = drone area
cat_drone_chaser = chaser drone
cat_drone_commander = commander drone
cat_drone_part = drone part
cat_drone_searcher = search drone
cat_enemy = enemy
cat_enemy_airship = enemy airship
cat_enemy_base = enemy base
cat_enemy_base_freezer = Frieza Force base
cat_enemy_boss = enemy boss
cat_enemy_group = enemy group
cat_enemy_quest = quest enemy
cat_fishing = fishing spot
cat_fish_school = fish school
cat_floating_island = to the floating island
cat_food_shop = food shop
cat_hunt = prey
cat_info_shop = information store
cat_item = item
cat_material_shop = material shop
cat_medical = medical room
cat_memory = memory
cat_npc = character
cat_ore = ore
cat_ore_rare = rare ore deposit
cat_portal = area exit
cat_practice = training ground
cat_practice_battle = practice battle
cat_practice_extra = extra training ground
cat_practice_group = group training ground
cat_practice_tough = tough training ground
cat_replay = story replay
cat_restaurant = restaurant
cat_return_main = return to the main story
cat_saiyan_hangout = Saiyan hangout
cat_skyplatform = sky platform
cat_submarine = submarine
cat_timemachine = time machine
cat_trainroom = training room
cat_treasure = treasure
cat_turtleschool = Turtle School
cat_villainous = villainous enemy
cat_villainous_boss = villainous boss
cat_windroad = wind tunnel
cfg_audio_cues = Audio cues
cfg_audio_descriptions = Cutscene descriptions
cfg_action_prompts = Action prompts
cfg_auto = automatic
cfg_braille = Braille output
cfg_closed = Settings closed
cfg_cue_volume = Cue volume
cfg_hint = D-pad up and down to move, left and right to change, B to close
cfg_lang_auto = automatic, game language
cfg_language = Language
cfg_off = off
cfg_on = on
cfg_pct = %d percent
cfg_radar_autotrack = Automatic radar
cfg_camera_compass = Camera compass
compass_n = North
compass_ne = North-east
compass_e = East
compass_se = South-east
compass_s = South
compass_sw = South-west
compass_w = West
compass_nw = North-west
cfg_title = Mod settings
combo_join = \splus\s
commu_lv = community level %s
compz_title = Z Encyclopedia
controller_prefix = controller:\s
dpad = d-pad
dpad_lr = d-pad left or right
dpad_ud = d-pad up or down
empty_socket = Empty panel
explore_off = explore off
explore_on = explore on
fish_button = the button
fish_buttons = %s, then %s
fish_hooked = Hooked!
fish_mash = mash %s
fish_press = press %s
gameover = Game Over
gauge_fmt = %s of %s
header.0 = Community
header.1 = Community board
header.10 = Customize
header.11 = Development
header.12 = Power up
header.13 = Cooking
header.14 = Skill tree
header.15 = Skill customize
header.16 = Quests
header.17 = Tutorial
header.18 = Load
header.19 = Dragon Balls
header.2 = Items
header.20 = Shop
header.21 = Area map
header.22 = Race
header.23 = Baseball
header.24 = Party
header.25 = Community quests
header.26 = System
header.27 = Shop info
header.28 = Past quests
header.29 = Meal time
header.3 = Options
header.30 = Food shop
header.31 = Material shop
header.32 = Parts trade
header.33 = Learning
header.34 = Training
header.35 = DLC
header.37 = Fast travel
header.4 = Save
header.5 = Soul Emblems
header.6 = Result
header.7 = Main menu
header.8 = World map
header.9 = Character
hp_enemy_fmt = %s, %d percent
hp_self_fmt = health %d percent
itemuse_levelup = level %s to %s
itemuse_prompt = Select which character will use the item
story_task_done = Done:
itemuse_party = Whole party: %s
wish_ready = Wish set. Move down to: %s
wish_granted = already granted
value_change = %s to %s
keyboard_prefix = key:\s
keyhelp.Btn_Key_All = direction
keyhelp.Btn_Key_Lr = left and right
keyhelp.Btn_Key_Ud = up and down
keyhelp.Btn_L1 = L1
keyhelp.Btn_L2 = L2
keyhelp.Btn_L3 = L3
keyhelp.Btn_Options = Options
keyhelp.Btn_Pad = touchpad
keyhelp.Btn_R1 = R1
keyhelp.Btn_R2 = R2
keyhelp.Btn_R3 = R3
keyhelp_auto_off = Action announcements off
keyhelp_auto_on = Action announcements on
keys.BackSpace = backspace
keys.CapsLock = caps lock
keys.Down = down arrow
keys.Eight = 8
keys.Enter = enter
keys.Escape = escape
keys.Five = 5
keys.Four = 4
keys.Left = left arrow
keys.LeftAlt = left alt
keys.LeftControl = left control
keys.LeftMouseButton = left click
keys.LeftShift = left shift
keys.MiddleMouseButton = middle click
keys.MouseScrollDown = scroll down
keys.MouseScrollUp = scroll up
keys.Nine = 9
keys.One = 1
keys.Right = right arrow
keys.RightAlt = right alt
keys.RightControl = right control
keys.RightMouseButton = right click
keys.RightShift = right shift
keys.Seven = 7
keys.Six = 6
keys.SpaceBar = space bar
keys.Tab = tab
keys.Three = 3
keys.ThumbMouseButton = mouse side button 1
keys.ThumbMouseButton2 = mouse side button 2
keys.Two = 2
keys.Up = up arrow
keys.Zero = 0
ki_required_fmt = Ki required %s
leader = leader
list_empty = Empty list
lvl = level %s
main_menu = Main menu
map_count_of = %s: %d of %d
map_empty = empty terrain
map_info_cursor = cursor on %s
map_info_empty = no travel points
map_info_hint = press %s for details
map_info_none = no destination selected, %d travel points
map_info_sel = selected %s, %d of %d
map_on_point = on %s, press confirm
map_point = point
map_travel_points = %d travel points: %s
map_villainous = villainous enemies
nav_ahead = ahead
nav_aiming = aiming at
nav_around = going around obstacle
nav_arrived = Objective reached
nav_arrived_pickup = You're here. Press the action button to interact
nav_at_marker = At the quest marker
nav_at_pickup = At the pickup
nav_face_interaction = Turn toward the target
nav_behind = behind
nav_clock = at %d o'clock
nav_companion = companion %d of %d
nav_down = below
nav_left = left
nav_level = level %d
nav_main = main quest
nav_marker_unavailable = Target marker unavailable
nav_meters = %d meters
nav_no_companion = No companions nearby
nav_no_target = No objective to track
nav_off = Quest radar off
nav_on = Quest radar on
nav_on_target = on target
nav_other = objective
nav_quest_mode = Quest objective
nav_right = right
nav_route_off = Route guidance off
nav_route_on = Route guidance on
nav_checked_route_direct = Direct destination bearing
nav_checked_route_orbs = Checked route guidance with available orb detours
nav_checked_route_planning = Checking a route
nav_checked_route_unavailable = A clear route could not be verified; pointing straight at the target
nav_checked_walk_unavailable = A walking route could not be verified; pointing straight at the target
nav_stuck = Blocked. Look for another way or try jumping
nav_flight_climb = Climb %d meters
nav_flight_descend = Descend %d meters
nav_flight_hold = Hold altitude
nav_side_area = Side quest search area
nav_tracked_side = Tracked side quest
nav_tracked_side_area = Tracked side quest search area
nav_side_marker_unavailable = No verified marker for the tracked side quest in this area
map_side_quest = Side quest
nav_same_level = level
nav_stealth_back = behind it
nav_stealth_front = in front, it can see you
nav_stealth_side = to its side
nav_stopped = Tracking stopped
nav_sub = sub quest
nav_tracking = Tracking %s, %d meters
nav_up = above
new_label = New
no_keyhelp = No button help
not_acquired = Not acquired
objective_none = No active objective
orb_blue = blue
orb_gold = gold
orb_green = green
orb_purple = purple
orb_red = red
orb_silver = silver
page = page %s of %s
party_charlist = Available characters
paused = Paused
placed = Placed:
pos = %d of %d
questretry_battles = Battles
questretry_screen = Time machine
questretry_substories = Episodes
race_booster = Booster
race_checkpoint = Checkpoint %s
race_count = %d of %d
race_jump = Jump
race_recover = Back on the route
race_stop = Stop
race_brake = Brake
race_unranked = Not in the ranking: %s
race_time_ms = %d minutes %d seconds
race_time_s = %d seconds
radar_cat_collectibles = Collectibles
radar_cat_companions = Companions
radar_cat_courses = Full-course meals
radar_cat_dmedals = D Medals
radar_cat_dmedals_count = %s, %d of %d collected
radar_cat_dragonball = Dragon Balls
radar_cat_drones = Drones
radar_cat_enemies = Enemies
radar_cat_exit = Exits
radar_cat_fishing = Fishing
radar_cat_gathering = Gathering
radar_cat_hunt = Hunt
radar_cat_minigames = Minigames
radar_cat_mining = Mining
radar_cat_npc = Characters
radar_cat_other = Other
radar_cat_quests = Quests
radar_cat_shops = Shops
radar_cat_sites = Sites
radar_cat_villainous = Villainous enemies
radar_chain_done = No items left in this category
radar_empty_cat = Empty category
radar_menu_off = Radar menu unavailable
radar_nothing = Nothing to track nearby
radar_loading = Scanning navigation targets
radar_loading_timeout = Targets are still loading. Try the target picker again
reader_fault = Part of the mod hit an error and will try again. Everything else keeps working
reader_engine_fault = Part of the mod was turned off after a game error. Restart the game if something stays silent
census_saved = Screen census saved to the Logs folder
census_failed = Could not save the screen census
reader_off = Menu reader off
reader_on = Menu reader on
result_new_record = New record
results_total = Total
save_changes = Save changes
saveload_empty = empty slot
shop = Shop
shop_buy_fmt = buy: %s
shop_have_fmt = owned: %s
shop_money_fmt = you have %s Zeni
skill_acquired = acquired
skill_assign = choose skill
skill_empty = empty slot
skill_ki = Ki required %s
skill_level = level %s
skill_locked = locked
skill_needs = needs: %s
skill_owned = you have: %s
skilltree_screen = skill tree
skilltree_zoomed_in = zoomed in
skilltree_zoomed_out = zoomed out
startlist.0 = Community
startlist.1 = Dragon Balls
startlist.10 = Load
startlist.11 = Options
startlist.12 = Tutorial
startlist.13 = Title screen
startlist.14 = Downloadable content
startlist.2 = Items
startlist.3 = Party
startlist.4 = Story
startlist.5 = Characters
startlist.6 = System
startlist.7 = Community board
startlist.8 = Soul Emblems
startlist.9 = Save
status_hp = HP
status_ki = Ki
status_pos = %d of %d
stick_l = left stick
stick_r = right stick
training = Super Attacks
)language";

constexpr std::string_view spanish_defaults = R"language(
agreement_doc_eula = Acuerdo de licencia
agreement_doc_fmt = documento %d
agreement_doc_kpi = Análisis de datos
agreement_doc_privacy = Política de privacidad
agreement_page_fmt = página %d de %d
agreement_screen = Acuerdo de privacidad. El documento se muestra como una imagen y el lector no puede leer su texto
animal_rare_fmt = %s (ejemplar raro)
animal_type_1 = dragón volador
animal_type_2 = ciervo
animal_type_3 = gallina
animal_type_4 = ave migratoria
animal_type_5 = pájaro pequeño
animal_type_6 = dinosaurio
animal_type_7 = lobo
animal_type_8 = perro
animal_type_9 = dinosaurio pequeño
assault_drone_count = Drones: %s
board_edge = No hay más paneles en esa dirección
board_free = libre
board_hint = %d paneles. Pulsa aceptar en un panel vacío para abrir Emblemas de alma y colocar uno. La cruceta salta entre paneles.
board_holding = Emblema en mano. Elige un panel con la cruceta o el cursor y acepta para colocarlo
board_socket = panel %d de %d
btn_cancel = Cancelar
btn_decide = Confirmar
button_fallback = botón %s
buttons.A = botón A
buttons.B = botón B
buttons.Back = botón Select
buttons.Down = cruceta abajo
buttons.L3 = clic del stick izquierdo
buttons.LB = botón LB
buttons.LT = gatillo LT
buttons.Left = cruceta izquierda
buttons.R3 = clic del stick derecho
buttons.RB = botón RB
buttons.RT = gatillo RT
buttons.Right = cruceta derecha
buttons.Start = botón Start
buttons.Up = cruceta arriba
buttons.X = botón X
buttons.Y = botón Y
cat_animal = animal
cat_bonfire = hoguera de cocina
cat_chest_plural = Cofres
cat_collect = punto de recolección
cook_unknown = receta aún no aprendida
cat_companion = compañero
cat_cooking_shop = cocina
cat_course_teacher = maestro de cocina
cat_develop = laboratorio de desarrollo
cat_dmedal = Medalla D
cat_dmedal_plural = Medallas D
cat_dragonball = Bola de Dragón
cat_drone = dron
cat_drone_area = zona de drones
cat_drone_chaser = dron perseguidor
cat_drone_commander = dron comandante
cat_drone_part = pieza de dron
cat_drone_searcher = dron vigía
cat_enemy = enemigo
cat_enemy_airship = aeronave enemiga
cat_enemy_base = base enemiga
cat_enemy_base_freezer = base del Ejército de Freezer
cat_enemy_boss = enemigo jefe
cat_enemy_group = grupo de enemigos
cat_enemy_quest = enemigo de misión
cat_fishing = zona de pesca
cat_fish_school = banco de peces
cat_floating_island = hacia la isla flotante
cat_food_shop = tienda de comida
cat_hunt = presa
cat_info_shop = tienda de información
cat_item = objeto
cat_material_shop = tienda de materiales
cat_medical = enfermería
cat_memory = recuerdo
cat_npc = personaje
cat_ore = mineral
cat_ore_rare = mineral raro
cat_portal = salida de zona
cat_practice = entrenamiento
cat_practice_battle = combate de práctica
cat_practice_extra = entrenamiento extra
cat_practice_group = entrenamiento en grupo
cat_practice_tough = campo de entrenamiento duro
cat_replay = repetición de historia
cat_restaurant = restaurante
cat_return_main = volver a la historia principal
cat_saiyan_hangout = refugio saiyan
cat_skyplatform = plataforma celeste
cat_submarine = submarino
cat_timemachine = máquina del tiempo
cat_trainroom = sala de entrenamiento
cat_treasure = tesoro
cat_turtleschool = Escuela Tortuga
cat_villainous = enemigo supervillano
cat_villainous_boss = jefe supervillano
cat_windroad = túnel de viento
cfg_audio_cues = Pistas de audio
cfg_audio_descriptions = Descripciones de escenas
cfg_action_prompts = Avisos de acción
cfg_auto = automático
cfg_braille = Salida braille
cfg_closed = Configuración cerrada
cfg_cue_volume = Volumen de pistas
cfg_hint = Cruceta arriba y abajo para moverte, izquierda y derecha para cambiar, B para cerrar
cfg_lang_auto = automático, idioma del juego
cfg_language = Idioma
cfg_off = desactivado
cfg_on = activado
cfg_pct = %d por ciento
cfg_radar_autotrack = Radar automático
cfg_camera_compass = Brújula de cámara
compass_n = Norte
compass_ne = Noreste
compass_e = Este
compass_se = Sureste
compass_s = Sur
compass_sw = Suroeste
compass_w = Oeste
compass_nw = Noroeste
cfg_title = Configuración del mod
combo_join = \smás\s
commu_lv = nivel de comunidad %s
compz_title = Enciclopedia Z
controller_prefix = mando:\s
dpad = cruceta
dpad_lr = cruceta izquierda o derecha
dpad_ud = cruceta arriba o abajo
empty_socket = Panel vacío
explore_off = explorar desactivado
explore_on = explorar activado
fish_button = el botón
fish_buttons = %s, luego %s
fish_hooked = ¡Enganchado!
fish_mash = machaca %s
fish_press = pulsa %s
gameover = Fin de la partida
gauge_fmt = %s de %s
header.0 = Comunidad
header.1 = Tablón de comunidad
header.10 = Personalizar
header.11 = Desarrollo
header.12 = Mejoras
header.13 = Cocina
header.14 = Árbol de habilidades
header.15 = Personalizar habilidades
header.16 = Misiones
header.17 = Tutorial
header.18 = Cargar
header.19 = Bolas de Dragón
header.2 = Objetos
header.20 = Tienda
header.21 = Mapa de zona
header.22 = Carrera
header.23 = Béisbol
header.24 = Grupo
header.25 = Misiones de comunidad
header.26 = Sistema
header.27 = Info de tienda
header.28 = Misiones pasadas
header.29 = Hora de comer
header.3 = Opciones
header.30 = Tienda de comida
header.31 = Tienda de materiales
header.32 = Intercambio de piezas
header.33 = Aprendizaje
header.34 = Entrenamiento
header.35 = DLC
header.37 = Viaje rápido
header.4 = Guardar
header.5 = Emblemas de alma
header.6 = Resultado
header.7 = Menú principal
header.8 = Mapa del mundo
header.9 = Personaje
hp_enemy_fmt = %s, %d por ciento
hp_self_fmt = vida %d por ciento
itemuse_levelup = nivel %s a %s
itemuse_prompt = Selecciona qué personaje usará el objeto
story_task_done = Hecho:
itemuse_party = Todo el grupo: %s
wish_ready = Deseo elegido. Baja hasta: %s
wish_granted = ya concedido
value_change = %s a %s
keyboard_prefix = tecla:\s
keyhelp.Btn_Key_All = dirección
keyhelp.Btn_Key_Lr = izquierda y derecha
keyhelp.Btn_Key_Ud = arriba y abajo
keyhelp.Btn_L1 = L1
keyhelp.Btn_L2 = L2
keyhelp.Btn_L3 = L3
keyhelp.Btn_Options = Options
keyhelp.Btn_Pad = panel táctil
keyhelp.Btn_R1 = R1
keyhelp.Btn_R2 = R2
keyhelp.Btn_R3 = R3
keyhelp_auto_off = Anuncio de acciones desactivado
keyhelp_auto_on = Anuncio de acciones activado
keys.BackSpace = retroceso
keys.CapsLock = bloq mayús
keys.Down = flecha abajo
keys.Eight = 8
keys.Enter = intro
keys.Escape = escape
keys.Five = 5
keys.Four = 4
keys.Left = flecha izquierda
keys.LeftAlt = alt izquierdo
keys.LeftControl = control izquierdo
keys.LeftMouseButton = clic izquierdo
keys.LeftShift = mayúsculas izquierda
keys.MiddleMouseButton = clic central
keys.MouseScrollDown = rueda abajo
keys.MouseScrollUp = rueda arriba
keys.Nine = 9
keys.One = 1
keys.Right = flecha derecha
keys.RightAlt = alt derecho
keys.RightControl = control derecho
keys.RightMouseButton = clic derecho
keys.RightShift = mayúsculas derecha
keys.Seven = 7
keys.Six = 6
keys.SpaceBar = barra espaciadora
keys.Tab = tabulador
keys.Three = 3
keys.ThumbMouseButton = botón lateral 1 del ratón
keys.ThumbMouseButton2 = botón lateral 2 del ratón
keys.Two = 2
keys.Up = flecha arriba
keys.Zero = 0
ki_required_fmt = Ki necesario %s
leader = líder
list_empty = Lista vacía
lvl = nivel %s
main_menu = Menú principal
map_count_of = %s: %d de %d
map_empty = terreno vacío
map_info_cursor = cursor en %s
map_info_empty = sin puntos de viaje
map_info_hint = pulsa %s para más detalles
map_info_none = sin destino seleccionado, %d puntos de viaje
map_info_sel = seleccionado %s, %d de %d
map_on_point = encima de %s, pulsa confirmar
map_point = punto
map_travel_points = %d puntos de viaje: %s
map_villainous = enemigos supervillanos
nav_ahead = adelante
nav_aiming = apuntando a
nav_around = rodeando obstáculo
nav_arrived = Objetivo alcanzado
nav_arrived_pickup = Has llegado. Pulsa el botón de acción para interactuar
nav_at_marker = En el marcador de la misión
nav_at_pickup = Junto al objeto
nav_face_interaction = Gira hacia el objetivo
nav_behind = detrás
nav_clock = a las %d
nav_companion = compañero %d de %d
nav_down = abajo
nav_left = izquierda
nav_level = nivel %d
nav_main = misión principal
nav_marker_unavailable = Marcador no disponible
nav_meters = %d metros
nav_no_companion = Sin compañeros cerca
nav_no_target = Sin objetivo que rastrear
nav_off = Radar de misión desactivado
nav_on = Radar de misión activado
nav_on_target = en la mira
nav_other = objetivo
nav_quest_mode = Objetivo de misión
nav_right = derecha
nav_route_off = Guía por ruta desactivada
nav_route_on = Guía por ruta activada
nav_checked_route_direct = Dirección directa al destino
nav_checked_route_orbs = Guía por ruta comprobada con desvíos disponibles para orbes
nav_checked_route_planning = Comprobando la ruta
nav_checked_route_unavailable = No se pudo comprobar una ruta despejada; apuntando directo al objetivo
nav_checked_walk_unavailable = No se pudo comprobar una ruta a pie; apuntando directo al objetivo
nav_stuck = Bloqueado. Busca otro camino o prueba a saltar
nav_flight_climb = Sube %d metros
nav_flight_descend = Baja %d metros
nav_flight_hold = Mantén la altitud
nav_side_area = Zona de búsqueda de misión secundaria
nav_tracked_side = Misión secundaria seguida
nav_tracked_side_area = Zona de búsqueda de la misión secundaria seguida
nav_side_marker_unavailable = No hay un marcador verificado de la misión secundaria seguida en esta zona
map_side_quest = Misión secundaria
nav_same_level = a nivel
nav_stealth_back = por detrás
nav_stealth_front = de frente, te puede ver
nav_stealth_side = de lado
nav_stopped = Rastreo detenido
nav_sub = misión secundaria
nav_tracking = Rastreando %s, %d metros
nav_up = arriba
new_label = Nuevo
no_keyhelp = No hay ayuda de botones
not_acquired = No conseguido
objective_none = Sin objetivo activo
orb_blue = azul
orb_gold = dorado
orb_green = verde
orb_purple = morado
orb_red = rojo
orb_silver = plateado
page = página %s de %s
party_charlist = Personajes disponibles
paused = Pausa
placed = Colocados:
pos = %d de %d
questretry_battles = Combates
questretry_screen = Máquina del tiempo
questretry_substories = Episodios
race_booster = Propulsor
race_checkpoint = Punto de control %s
race_count = %d de %d
race_jump = Salta
race_recover = De vuelta en la ruta
race_stop = Para
race_brake = Frena
race_unranked = Fuera de la clasificación: %s
race_time_ms = %d minutos %d segundos
race_time_s = %d segundos
radar_cat_collectibles = Coleccionables
radar_cat_companions = Compañeros
radar_cat_courses = Platos completos
radar_cat_dmedals = Medallas D
radar_cat_dmedals_count = %s, %d de %d recogidas
radar_cat_dragonball = Bolas de Dragón
radar_cat_drones = Drones
radar_cat_enemies = Enemigos
radar_cat_exit = Salidas
radar_cat_fishing = Pesca
radar_cat_gathering = Recolección
radar_cat_hunt = Caza
radar_cat_minigames = Minijuegos
radar_cat_mining = Minería
radar_cat_npc = Personajes
radar_cat_other = Otros
radar_cat_quests = Misiones
radar_cat_shops = Tiendas
radar_cat_sites = Sitios
radar_cat_villainous = Enemigos supervillanos
radar_chain_done = No quedan objetos en la categoría
radar_empty_cat = Categoría vacía
radar_menu_off = Menú de rastreo no disponible
radar_nothing = No hay nada que rastrear cerca
radar_loading = Buscando objetivos cercanos
radar_loading_timeout = Los objetivos aún se están cargando. Vuelve a abrir el menú de rastreo
reader_fault = Una parte del mod tuvo un error y lo volverá a intentar. Todo lo demás sigue funcionando
reader_engine_fault = Se desactivó parte del mod tras un error del juego. Reinicia el juego si algo queda en silencio
census_saved = Censo de pantalla guardado en la carpeta Logs
census_failed = No se pudo guardar el censo de pantalla
reader_off = Lector de menús desactivado
reader_on = Lector de menús activado
result_new_record = Nuevo récord
results_total = Total
save_changes = Guardar cambios
saveload_empty = ranura vacía
shop = Tienda
shop_buy_fmt = comprar: %s
shop_have_fmt = tienes: %s
shop_money_fmt = tienes %s Zeni
skill_acquired = adquirida
skill_assign = elegir habilidad
skill_empty = ranura vacía
skill_ki = Ki necesario %s
skill_level = nivel %s
skill_locked = bloqueada
skill_needs = necesita: %s
skill_owned = tienes: %s
skilltree_screen = árbol de habilidades
skilltree_zoomed_in = vista acercada
skilltree_zoomed_out = vista alejada
startlist.0 = Comunidad
startlist.1 = Bolas de Dragón
startlist.10 = Cargar
startlist.11 = Opciones
startlist.12 = Tutorial
startlist.13 = Pantalla de título
startlist.14 = Contenido descargable
startlist.2 = Objetos
startlist.3 = Grupo
startlist.4 = Historia
startlist.5 = Personajes
startlist.6 = Sistema
startlist.7 = Tablero de la comunidad
startlist.8 = Emblemas de alma
startlist.9 = Guardar
status_hp = PS
status_ki = Ki
status_pos = %d de %d
stick_l = stick izquierdo
stick_r = stick derecho
training = Super ataques
board_holding_named = Sosteniendo %s
board_empty_hand = Nada en la mano
board_choose = Elige un emblema para sostenerlo. Elegirlo no lo coloca.
board_nearest = Panel más cercano: %s, %s
board_roster = Paneles
board_occupied = Panel ocupado; nombre del emblema no disponible
board_panel_unknown = El panel %d aún no se puede leer
board_action_choose = Confirmar: elegir un emblema. Cancelar: salir del tablero.
board_action_pickup = Confirmar: recoger. Cancelar: salir del tablero.
board_action_place = Confirmar: colocar aquí. Cancelar: devolver.
board_action_swap = Confirmar: intercambiar emblemas. Cancelar: devolver.
board_action_return = Confirmar: devolver aquí. Cancelar: devolver.
board_action_leader = Panel fijo del líder. Cancelar: salir del tablero.
board_action_leader_held = Panel fijo del líder. Elige otro panel. Cancelar: devolver.
board_action_between = Muévete a un panel para colocar. Cancelar: devolver.
board_action_tutorial = Sigue la instrucción actual del tutorial. F2 lee los controles.
board_action_unknown = El estado del emblema aún no se puede leer. F2 lee los controles.
board_direction_up = arriba
board_direction_down = abajo
board_direction_left = a la izquierda
board_direction_right = a la derecha
board_direction_up_left = arriba a la izquierda
board_direction_up_right = arriba a la derecha
board_direction_down_left = abajo a la izquierda
board_direction_down_right = abajo a la derecha
board_result_placed = %s colocado en el panel %d
board_result_moved = %s movido del panel %d al panel %d
board_result_swapped = %s intercambiado con %s en el panel %d
board_result_returned = %s devuelto al panel %d
board_result_removed = %s retirado del panel %d
board_result_cancelled = Colocación cancelada; el tablero no cambió
board_result_replaced = %s colocado en lugar de %s en el panel %d
nav_arrived_area = En la zona de recolección, no en un objeto concreto
nav_near_marker = Cerca del marcador de misión, %s
nav_named_area = Zona de %s
nav_guidance_planning = Calculando ruta. Por ahora, dirección directa al destino
nav_guidance_fallback = Ruta no disponible. Dirección directa al destino
nav_guidance_around = Rodeando un obstáculo
nav_leaving_building = Primero, hacia la salida
nav_guidance_detour = Pequeño desvío por orbes
nav_guidance_rejoin = Volviendo a la ruta al destino
nav_guidance_orbs_unavailable = Desvíos por orbes no disponibles
nav_height_above = %d metros más arriba
nav_height_below = %d metros más abajo
nav_height_level = a la misma altura
nav_height_unknown = altura no disponible
radar_loading = Buscando objetivos de navegación
radar_loading_timeout = Los objetivos aún se están cargando. Vuelve a abrir el selector de objetivos
nav_clock_1 = a la 1
)language";

std::string_view trim(std::string_view text)
{
    const auto start = text.find_first_not_of(whitespace);
    if (start == std::string_view::npos) return {};
    return text.substr(start, text.find_last_not_of(whitespace) - start + 1);
}

std::string resolve_language(std::string_view requested)
{
    constexpr std::string_view message_path = "/Message/";
    if (const auto root = requested.find(message_path); root != std::string_view::npos) {
        requested.remove_prefix(root + message_path.size());
        const auto platform_end = requested.find('/');
        if (platform_end == std::string_view::npos) return std::string(english);
        requested.remove_prefix(platform_end + 1);
        requested = requested.substr(0, requested.find('/'));
    }

    std::string result(trim(requested));
    std::ranges::transform(result, result.begin(), [](char ch) {
        return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + 'a' - 'A') : ch;
    });
    if (result == latin_american_spanish || result == "es-mx") return std::string(latin_american_spanish);
    const auto is_letter = [](char ch) { return ch >= 'a' && ch <= 'z'; };
    if (result.size() == 5 && (result[2] == '_' || result[2] == '-') &&
        is_letter(result[3]) && is_letter(result[4])) {
        result.resize(2);
    }
    // Two-letter game locales can load a community translation even if the
    // base code is absent from the settings menu choices.
    if (result.size() == 2 && std::ranges::all_of(result, is_letter)) return result;
    return std::string(english);
}

std::string qualified(std::string_view group, std::string_view token)
{
    std::string name(group);
    name += '.';
    name += token;
    return name;
}

bool numeric_group(std::string_view group)
{
    return group == "header" || group == "startlist";
}

bool structured_name(std::string_view name)
{
    const auto dot = name.find('.');
    if (dot == std::string_view::npos || dot + 1 == name.size()) return false;
    const auto group = name.substr(0, dot);
    return numeric_group(group) || group == "buttons" || group == "keyhelp" || group == "keys";
}

std::string decode_value(std::string_view value)
{
    std::string decoded;
    decoded.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\\' && i + 1 < value.size()) {
            if (value[i + 1] == 'n' || value[i + 1] == 's') {
                decoded += value[++i] == 'n' ? '\n' : ' ';
                continue;
            }
        }
        decoded += value[i];
    }
    return decoded;
}

Dictionary parse(std::istream& input)
{
    Dictionary result;
    bool first = true;
    for (std::string line; std::getline(input, line);) {
        std::string_view row(line);
        if (first && row.starts_with(utf8_bom)) row.remove_prefix(utf8_bom.size());
        first = false;
        row = trim(row);
        const auto separator = row.find('=');
        if (row.starts_with('#') || separator == 0 || separator == std::string_view::npos) continue;

        const auto name = trim(row.substr(0, separator));
        const auto value = trim(row.substr(separator + 1));
        const auto dot = name.find('.');
        if (dot != std::string_view::npos && dot + 1 < name.size() && numeric_group(name.substr(0, dot))) {
            const auto index = trim(name.substr(dot + 1));
            if (index.empty()) continue;
            unsigned id = 0;
            const auto end = index.data() + index.size();
            const auto parsed = std::from_chars(index.data(), end, id);
            if (parsed.ec != std::errc{} || parsed.ptr != end || id > UINT8_MAX) continue;
            result.insert_or_assign(qualified(name.substr(0, dot), std::to_string(id)), decode_value(value));
        } else {
            result.insert_or_assign(std::string(name), decode_value(value));
        }
    }
    return result;
}

Dictionary parse_defaults(std::string_view text)
{
    std::istringstream stream{std::string(text)};
    return parse(stream);
}

const Dictionary& builtin(std::string_view code)
{
    if (code == english) {
        static const auto entries = parse_defaults(english_defaults);
        return entries;
    }
    if (code == spanish || code == latin_american_spanish) {
        static const auto entries = parse_defaults(spanish_defaults);
        return entries;
    }
    static const Dictionary empty;
    return empty;
}

bool read_file(const std::filesystem::path& directory, std::string_view code, Dictionary& entries)
{
    std::ifstream input(directory / (std::string(code) + ".txt"), std::ios::binary);
    if (!input) return false;
    auto read = parse(input);
    if (!input.eof() || input.bad()) return false;
    entries = std::move(read);
    return true;
}

const std::string* find(const Dictionary& entries, const std::string& name)
{
    const auto entry = entries.find(name);
    return entry == entries.end() ? nullptr : &entry->second;
}

const std::string* selected(
    const Dictionary& entries, std::string_view code, const std::string& name)
{
    if (const auto* value = find(entries, name)) return value;
    return find(builtin(code), name);
}

std::string format_button(std::string_view format, std::string_view token)
{
    std::string result;
    for (std::size_t i = 0; i < format.size(); ++i) {
        if (format[i] != '%') {
            result += format[i];
            continue;
        }
        if (++i == format.size()) return std::string(token);
        if (format[i] == 's') {
            result += token;
        } else if (format[i] == '%') {
            result += '%';
        } else {
            return std::string(token);
        }
    }
    return result;
}

}

bool Language::load(const std::filesystem::path& directory, std::string_view code)
{
    code_ = resolve_language(code);
    Dictionary overlay;
    Dictionary english_overlay;
    bool loaded = read_file(directory, code_, overlay);
    if (code_ == latin_american_spanish) {
        Dictionary base;
        const bool base_loaded = read_file(directory, spanish, base);
        overlay.merge(base);
        loaded = loaded || base_loaded;
    }
    if (code_ != english) read_file(directory, english, english_overlay);
    entries_ = std::move(overlay);
    english_entries_ = std::move(english_overlay);
    return loaded;
}

std::string Language::text(std::string_view key) const
{
    const std::string name(key);
    if (structured_name(name)) return name;
    if (const auto* value = selected(entries_, code_, name)) return *value;
    if (const auto* value = find(english_entries_, name)) return *value;
    if (const auto* value = find(builtin(english), name)) return *value;
    return name;
}

std::string Language::lookup_nested(std::string name, std::string_view fallback) const
{
    if (const auto* value = selected(entries_, code_, name)) return *value;
    if (const auto* value = find(builtin(english), name)) return *value;
    return std::string(fallback);
}

std::string Language::header(std::uint8_t id) const
{
    return lookup_nested(qualified("header", std::to_string(id)));
}

std::string Language::start_list(std::uint8_t id) const
{
    return lookup_nested(qualified("startlist", std::to_string(id)));
}

std::string Language::button(std::string_view token) const
{
    const auto base = code_ == "es" ? std::string_view("es") : english;
    if (const auto* value = selected(entries_, base, qualified("buttons", token))) return *value;
    if (const auto* format = selected(entries_, base, "button_fallback")) {
        return format_button(*format, token);
    }
    return std::string(token);
}

std::string Language::key(std::string_view token) const
{
    if (token.empty()) return {};
    return lookup_nested(qualified("keys", token), token);
}

std::string Language::keyhelp(std::string_view token) const
{
    return lookup_nested(qualified("keyhelp", token));
}

std::string Language::section(std::string_view token) const
{
    if (token.empty()) return {};
    const auto entry = std::ranges::find(section_tokens, token);
    if (entry != section_tokens.end()) {
        const auto id = static_cast<std::uint8_t>(entry - section_tokens.begin());
        return lookup_nested(qualified("header", std::to_string(id)), token);
    }
    std::string fallback(token);
    std::ranges::replace(fallback, '_', ' ');
    return fallback;
}

std::string Language::language_name(std::string_view code) const
{
    if (code == "auto") return text("cfg_lang_auto");
    const auto entry = std::ranges::find(language_codes, code);
    if (entry == language_codes.end()) return std::string(code);
    std::string name(language_names[entry - language_codes.begin()]);
    name += " (";
    name += code;
    name += ')';
    return name;
}

}
