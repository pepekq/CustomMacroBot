#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/HardStreak.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/file.hpp>
#include <vector>
#include <string>
#include <fstream>
#include <random>
#include <algorithm>
#include <cmath>
#include <filesystem>
using namespace geode::prelude;
namespace fs = std::filesystem;
struct MacroAction {
int frame;
bool down;
int button;
bool player1;
};
struct PreloadedClick {
FMOD::Sound* sound = nullptr;
unsigned int startOffsetPcm = 0;
};
enum class BotMode {
Disabled,
RecordArmed,
Recording,
Playback
};
class BotEngine {
public:
BotMode mode = BotMode::Disabled;
int currentFrame = 0;
size_t playbackIndex = 0;
std::vector<MacroAction> actions;
std::vector<size_t> checkpointActionCounts;
std::vector<PreloadedClick> clickSounds;
std::vector<PreloadedClick> releaseSounds;
bool clickbotEnabled = true;
float waveTrailScale = 1.0f;
std::mt19937 rng{std::random_device{}()};
void resetRuntime() {
currentFrame = 0;
playbackIndex = 0;
checkpointActionCounts.clear();
}
void syncPlaybackToCurrentFrame() {
playbackIndex = 0;
while (playbackIndex < actions.size() && actions[playbackIndex].frame < currentFrame) {
playbackIndex++;
}
}
bool saveMacro(const std::string& customName) {
if (actions.empty()) {
Notification::create("Макрос пуст — сначала запишите его в практике!", NotificationIcon::Warning)->show();
return false;
}
std::string safeName = customName.empty() ? "macro" : customName;
for (char& c : safeName) {
if (c == '/' || c == '\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
c = '_';
}
}
auto dir = Mod::get()->getSaveDir() / "macros";
std::error_code ec;
fs::create_directories(dir, ec);
auto filePath = dir / (safeName + ".macro");
std::ofstream out(filePath, std::ios::binary);
if (!out.is_open()) {
Notification::create("Ошибка сохранения файла!", NotificationIcon::Error)->show();
return false;
}
for (const auto& act : actions) {
out << act.frame << " " << (act.down ? 1 : 0) << " " << act.button << " " << (act.player1 ? 1 : 0) << "\n";
}
out.close();
Notification::create("Сохранено: " + safeName, NotificationIcon::Success)->show();
return true;
}
bool loadMacro(const fs::path& filePath) {
std::ifstream in(filePath, std::ios::binary);
if (!in.is_open()) {
Notification::create("Не удалось открыть макрос!", NotificationIcon::Error)->show();
return false;
}
actions.clear();
int frame = 0, downInt = 0, button = 1, p1Int = 1;
while (in >> frame >> downInt >> button >> p1Int) {
actions.push_back({frame, downInt != 0, button, p1Int != 0});
}
in.close();
if (actions.empty()) {
Notification::create("Файл макроса пуст!", NotificationIcon::Warning)->show();
return false;
}
return true;
}
void clearClickSounds() {
for (auto& item : clickSounds) {
if (item.sound) item.sound->release();
}
for (auto& item : releaseSounds) {
if (item.sound) item.sound->release();
}
clickSounds.clear();
releaseSounds.clear();
}
PreloadedClick loadSoundWithTrim(const fs::path& path) {
PreloadedClick result;
auto engine = FMODAudioEngine::sharedEngine();
if (!engine || !engine->m_system) return result;
FMOD::Sound* snd = nullptr;
std::string pathStr = geode::utils::string::pathToString(path);
if (engine->m_system->createSound(pathStr.c_str(), FMOD_CREATESAMPLE | FMOD_2D | FMOD_LOOP_OFF, nullptr, &snd) != FMOD_OK || !snd) {
return result;
}
FMOD_SOUND_TYPE type;
FMOD_SOUND_FORMAT format;
int channels = 0, bits = 0;
if (snd->getFormat(&type, &format, &channels, &bits) == FMOD_OK && channels > 0) {
unsigned int lengthBytes = 0;
snd->getLength(&lengthBytes, FMOD_TIMEUNIT_PCMBYTES);
void* ptr1 = nullptr;
void* ptr2 = nullptr;
unsigned int len1 = 0, len2 = 0;
if (lengthBytes > 0 && snd->lock(0, lengthBytes, &ptr1, &ptr2, &len1, &len2) == FMOD_OK && ptr1) {
unsigned int bytesPerSample = (bits / 8) * channels;
unsigned int totalSamples = (bytesPerSample > 0) ? (len1 / bytesPerSample) : 0;
if (format == FMOD_SOUND_FORMAT_PCM16 && bytesPerSample >= 2) {
const int16_t* samples = static_cast<const int16_t*>(ptr1);
const int16_t threshold = 650;
for (unsigned int i = 0; i < totalSamples; ++i) {
bool loud = false;
for (int ch = 0; ch < channels; ++ch) {
if (std::abs(samples[i * channels + ch]) > threshold) {
loud = true;
break;
}
}
if (loud) {
result.startOffsetPcm = i;
break;
}
}
}
snd->unlock(ptr1, ptr2, len1, len2);
}
}
result.sound = snd;
return result;
}
void loadClickpackFromZip(const fs::path& zipPath) {
auto extractDir = Mod::get()->getSaveDir() / "clickpack_extracted";
std::error_code ec;
fs::remove_all(extractDir, ec);
fs::create_directories(extractDir, ec);
auto unzipRes = geode::utils::file::Unzip::intoDir(zipPath, extractDir, false);
if (unzipRes.isErr()) {
Notification::create("Ошибка распаковки ZIP!", NotificationIcon::Error)->show();
return;
}
clearClickSounds();
auto isAudioFile = [](const fs::path& p) {
std::string ext = geode::utils::string::toLower(geode::utils::string::pathToString(p.extension()));
return ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac";
};
for (const auto& entry : fs::recursive_directory_iterator(extractDir, ec)) {
if (!entry.is_directory()) continue;
std::string folderName = geode::utils::string::toLower(
geode::utils::string::pathToString(entry.path().filename())
);
if (folderName == "click" || folderName == "clicks") {
for (const auto& file : fs::directory_iterator(entry.path(), ec)) {
if (file.is_regular_file() && isAudioFile(file.path())) {
auto loaded = loadSoundWithTrim(file.path());
if (loaded.sound) clickSounds.push_back(loaded);
}
}
} else if (folderName == "release" || folderName == "releases") {
for (const auto& file : fs::directory_iterator(entry.path(), ec)) {
if (file.is_regular_file() && isAudioFile(file.path())) {
auto loaded = loadSoundWithTrim(file.path());
if (loaded.sound) releaseSounds.push_back(loaded);
}
}
}
}
std::string msg = fmt::format("Загружено: {} click, {} release", clickSounds.size(), releaseSounds.size());
Notification::create(msg, (clickSounds.empty() && releaseSounds.empty()) ? NotificationIcon::Warning : NotificationIcon::Success)->show();
}
void playBotClickSound(bool down) {
if (!clickbotEnabled) return;
auto& pool = down ? clickSounds : releaseSounds;
if (pool.empty()) return;
std::uniform_int_distribution<size_t> dist(0, pool.size() - 1);
const auto& chosen = pool[dist(rng)];
if (!chosen.sound) return;
auto engine = FMODAudioEngine::sharedEngine();
if (!engine || !engine->m_system) return;
FMOD::Channel* channel = nullptr;
if (engine->m_system->playSound(chosen.sound, nullptr, true, &channel) == FMOD_OK && channel) {
if (chosen.startOffsetPcm > 0) {
channel->setPosition(chosen.startOffsetPcm, FMOD_TIMEUNIT_PCM);
}
channel->setVolume(1.0f);
channel->setPaused(false);
}
}
};
static BotEngine g_bot;
class SaveMacroPopup : public geode::Popup<std::string const&> {
protected:
TextInput* m_nameInput = nullptr;
bool setup(std::string const& defaultName) override {
this->setTitle("Сохранить макрос");
auto winSize = m_mainLayer->getContentSize();
m_nameInput = TextInput::create(220.f, "Название макроса", "bigFont.fnt");
m_nameInput->setString(defaultName);
m_nameInput->setPosition({winSize.width / 2.f, winSize.height / 2.f + 10.f});
m_mainLayer->addChild(m_nameInput);
auto saveSpr = ButtonSprite::create("Сохранить", "goldFont.fnt", "GJ_button_01.png", 0.8f);
auto saveBtn = CCMenuItemSpriteExtra::create(saveSpr, this, menu_selector(SaveMacroPopup::onConfirmSave));
saveBtn->setPosition({winSize.width / 2.f, 35.f});
m_buttonMenu->addChild(saveBtn);
return true;
}
void onConfirmSave(CCObject*) {
std::string name = m_nameInput->getString();
if (g_bot.saveMacro(name)) {
this->onClose(nullptr);
}
}
public:
static SaveMacroPopup* create(std::string const& defaultName) {
auto ret = new SaveMacroPopup();
if (ret && ret->initAnchored(280.f, 150.f, defaultName)) {
ret->autorelease();
return ret;
}
CC_SAFE_DELETE(ret);
return nullptr;
}
};
class MacroMenuPopup : public geode::Popup<> {
protected:
CCLabelBMFont* m_statusLabel = nullptr;
Slider* m_waveSlider = nullptr;
TextInput* m_waveInput = nullptr;
bool setup() override {
this->setTitle("MacroBot & Clicks");
auto winSize = m_mainLayer->getContentSize();
m_statusLabel = CCLabelBMFont::create(getStatusText().c_str(), "goldFont.fnt");
m_statusLabel->setScale(0.55f);
m_statusLabel->setPosition({winSize.width / 2.f, winSize.height - 45.f});
m_mainLayer->addChild(m_statusLabel);
auto recSpr = ButtonSprite::create("Записать макрос", "goldFont.fnt", "GJ_button_06.png", 0.7f);
auto recBtn = CCMenuItemSpriteExtra::create(recSpr, this, menu_selector(MacroMenuPopup::onArmRecord));
recBtn->setPosition({winSize.width / 2.f, winSize.height - 80.f});
m_buttonMenu->addChild(recBtn);
auto saveSpr = ButtonSprite::create("Сохранить макрос", "goldFont.fnt", "GJ_button_02.png", 0.7f);
auto saveBtn = CCMenuItemSpriteExtra::create(saveSpr, this, menu_selector(MacroMenuPopup::onOpenSave));
saveBtn->setPosition({winSize.width / 2.f, winSize.height - 118.f});
m_buttonMenu->addChild(saveBtn);
auto playSpr = ButtonSprite::create("Пройти с макросом", "goldFont.fnt", "GJ_button_01.png", 0.7f);
auto playBtn = CCMenuItemSpriteExtra::create(playSpr, this, menu_selector(MacroMenuPopup::onPickAndPlayMacro));
playBtn->setPosition({winSize.width / 2.f, winSize.height - 156.f});
m_buttonMenu->addChild(playBtn);
auto zipSpr = ButtonSprite::create("Загрузить клики (.zip)", "goldFont.fnt", "GJ_button_04.png", 0.65f);
auto zipBtn = CCMenuItemSpriteExtra::create(zipSpr, this, menu_selector(MacroMenuPopup::onPickClickZip));
zipBtn->setPosition({winSize.width / 2.f, winSize.height - 194.f});
m_buttonMenu->addChild(zipBtn);
auto waveLabel = CCLabelBMFont::create("След волны (0.1 - 67):", "bigFont.fnt");
waveLabel->setScale(0.45f);
waveLabel->setPosition({winSize.width / 2.f - 45.f, 45.f});
m_mainLayer->addChild(waveLabel);
m_waveInput = TextInput::create(65.f, "1.0", "bigFont.fnt");
m_waveInput->setString(fmt::format("{:.1f}", g_bot.waveTrailScale));
m_waveInput->setPosition({winSize.width / 2.f + 85.f, 45.f});
m_waveInput->setCallback([this](std::string const& str) {
if (auto val = geode::utils::numFromString<float>(str)) {
float clamped = std::clamp(val.unwrap(), 0.1f, 67.0f);
g_bot.waveTrailScale = clamped;
if (m_waveSlider) {
m_waveSlider->setValue((clamped - 0.1f) / (67.0f - 0.1f));
}
}
});
m_mainLayer->addChild(m_waveInput);
m_waveSlider = Slider::create(this, menu_selector(MacroMenuPopup::onWaveSliderChanged), 0.75f);
m_waveSlider->setValue((g_bot.waveTrailScale - 0.1f) / (67.0f - 0.1f));
m_waveSlider->setPosition({winSize.width / 2.f, 20.f});
m_mainLayer->addChild(m_waveSlider);
return true;
}
std::string getStatusText() {
switch (g_bot.mode) {
case BotMode::RecordArmed: return "Статус: Ожидание Practice Mode...";
case BotMode::Recording:   return fmt::format("Статус: Запись ({} кликов)", g_bot.actions.size());
case BotMode::Playback:    return "Статус: Прохождение макросом ВКЛ";
default:                   return "Статус: Отключен";
}
}
void refreshStatus() {
if (m_statusLabel) {
m_statusLabel->setString(getStatusText().c_str());
}
}
void onWaveSliderChanged(CCObject*) {
float percent = m_waveSlider->getThumb()->getValue();
float val = 0.1f + percent * (67.0f - 0.1f);
g_bot.waveTrailScale = std::clamp(val, 0.1f, 67.0f);
if (m_waveInput) {
m_waveInput->setString(fmt::format("{:.1f}", g_bot.waveTrailScale));
}
}
void onArmRecord(CCObject*) {
if (g_bot.mode == BotMode::RecordArmed || g_bot.mode == BotMode::Recording) {
g_bot.mode = BotMode::Disabled;
Notification::create("Запись выключена", NotificationIcon::Info)->show();
} else {
g_bot.actions.clear();
g_bot.resetRuntime();
if (auto pl = PlayLayer::get(); pl && pl->m_isPracticeMode) {
g_bot.mode = BotMode::Recording;
Notification::create("Запись в Practice Mode началась!", NotificationIcon::Success)->show();
} else {
g_bot.mode = BotMode::RecordArmed;
Notification::create("Зайдите в Practice Mode для старта записи", NotificationIcon::Info)->show();
}
}
refreshStatus();
}
void onOpenSave(CCObject*) {
std::string defaultName = "Macro";
if (auto pl = PlayLayer::get(); pl && pl->m_level) {
defaultName = pl->m_level->m_levelName;
}
SaveMacroPopup::create(defaultName)->show();
}
void onPickAndPlayMacro(CCObject*) {
if (g_bot.mode == BotMode::Playback) {
g_bot.mode = BotMode::Disabled;
Notification::create("Прохождение макросом остановлено", NotificationIcon::Info)->show();
refreshStatus();
return;
}
auto macroDir = Mod::get()->getSaveDir() / "macros";
std::error_code ec;
fs::create_directories(macroDir, ec);
file::FilePickOptions opts;
opts.defaultPath = macroDir;
opts.filters.push_back({"Macro Files", {"*.macro"}});
file::pick(file::PickMode::OpenFile, opts).listen([this](Result<fs::path>* res) {
if (!res || res->isErr()) return;
auto path = res->unwrap();
if (g_bot.loadMacro(path)) {
g_bot.mode = BotMode::Playback;
g_bot.syncPlaybackToCurrentFrame();
Notification::create("Макрос запущен с текущей позиции!", NotificationIcon::Success)->show();
refreshStatus();
}
});
}
void onPickClickZip(CCObject*) {
file::FilePickOptions opts;
opts.filters.push_back({"ZIP Archives", {"*.zip"}});
file::pick(file::PickMode::OpenFile, opts).listen([](Result<fs::path>* res) {
if (!res || res->isErr()) return;
g_bot.loadClickpackFromZip(res->unwrap());
});
}
public:
static MacroMenuPopup* create() {
auto ret = new MacroMenuPopup();
if (ret && ret->initAnchored(320.f, 260.f)) {
ret->autorelease();
return ret;
}
CC_SAFE_DELETE(ret);
return nullptr;
}
};
class $modify(BotGameLayer, GJBaseGameLayer) {
void processCommands(float dt) {
if (g_bot.mode == BotMode::Playback) {
while (g_bot.playbackIndex < g_bot.actions.size() &&
g_bot.actions[g_bot.playbackIndex].frame <= g_bot.currentFrame) {
const auto& act = g_bot.actions[g_bot.playbackIndex];
GJBaseGameLayer::handleButton(act.down, act.button, act.player1);
g_bot.playBotClickSound(act.down);
g_bot.playbackIndex++;
}
}
GJBaseGameLayer::processCommands(dt);
if (g_bot.mode == BotMode::Recording || g_bot.mode == BotMode::Playback) {
g_bot.currentFrame++;
}
}
void handleButton(bool down, int button, bool isPlayer1) {
if (g_bot.mode == BotMode::Playback) {
return;
}
if (g_bot.mode == BotMode::Recording) {
if (auto pl = PlayLayer::get(); pl && pl->m_isPracticeMode) {
g_bot.actions.push_back({g_bot.currentFrame, down, button, isPlayer1});
}
}
GJBaseGameLayer::handleButton(down, button, isPlayer1);
}
};
class $modify(BotPlayLayer, PlayLayer) {
void togglePracticeMode(bool practice) {
PlayLayer::togglePracticeMode(practice);
if (practice && g_bot.mode == BotMode::RecordArmed) {
g_bot.mode = BotMode::Recording;
g_bot.actions.clear();
g_bot.resetRuntime();
Notification::create("Practice Mode: запись макроса началась!", NotificationIcon::Success)->show();
} else if (!practice && g_bot.mode == BotMode::Recording) {
g_bot.mode = BotMode::Disabled;
Notification::create("Запись завершена! Нажмите Сохранить макрос.", NotificationIcon::Info)->show();
}
}
CheckpointObject* markCheckpoint() {
auto cp = PlayLayer::markCheckpoint();
if (g_bot.mode == BotMode::Recording && cp) {
g_bot.checkpointActionCounts.push_back(g_bot.actions.size());
}
return cp;
}
void removeLastCheckpoint() {
PlayLayer::removeLastCheckpoint();
if (g_bot.mode == BotMode::Recording && !g_bot.checkpointActionCounts.empty()) {
g_bot.checkpointActionCounts.pop_back();
}
}
void resetLevel() {
if (this->m_isPracticeMode && g_bot.mode == BotMode::RecordArmed) {
g_bot.mode = BotMode::Recording;
g_bot.actions.clear();
g_bot.resetRuntime();
}
if (g_bot.mode == BotMode::Recording && this->m_isPracticeMode && !g_bot.checkpointActionCounts.empty()) {
size_t savedCount = g_bot.checkpointActionCounts.back();
if (savedCount <= g_bot.actions.size()) {
g_bot.actions.resize(savedCount);
}
g_bot.currentFrame = g_bot.actions.empty() ? 0 : g_bot.actions.back().frame;
} else {
g_bot.currentFrame = 0;
g_bot.playbackIndex = 0;
if (g_bot.mode == BotMode::Recording) {
g_bot.actions.clear();
g_bot.checkpointActionCounts.clear();
}
}
PlayLayer::resetLevel();
}
void levelComplete() {
if (g_bot.mode == BotMode::Recording) {
g_bot.mode = BotMode::Disabled;
Notification::create("Уровень пройден! Перезайдите и сохраните макрос.", NotificationIcon::Success)->show();
}
PlayLayer::levelComplete();
}
};
class $modify(BotHardStreak, HardStreak) {
void updateStroke(float dt) {
float originalPulse = this->m_pulseSize;
this->m_pulseSize = originalPulse * g_bot.waveTrailScale;
HardStreak::updateStroke(dt);
this->m_pulseSize = originalPulse;
}
};
class $modify(BotPauseLayer, PauseLayer) {
void customSetup() {
PauseLayer::customSetup();
auto menu = this->getChildByID("right-button-menu");
if (!menu) menu = this->getChildByID("center-button-menu");
if (!menu) return;
auto btnSpr = ButtonSprite::create("Меню", "goldFont.fnt", "GJ_button_01.png", 0.8f);
auto btn = CCMenuItemSpriteExtra::create(btnSpr, this, menu_selector(BotPauseLayer::onOpenMacroMenu));
btn->setID("custom-macro-menu-btn");
menu->addChild(btn);
menu->updateLayout();
}
void onOpenMacroMenu(CCObject*) {
MacroMenuPopup::create()->show();
}
};
