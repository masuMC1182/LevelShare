#include <Geode/binding/LocalLevelManager.hpp>
#include <Geode/Geode.hpp>
#include <Geode/modify/CreatorLayer.hpp>
#include <Geode/modify/EditLevelLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/utils/general.hpp>
using namespace geode::prelude;
static constexpr auto endpoint = "https://script.google.com/macros/s/AKfycbxTOfjrH1Z2CDm_4bGxF7JgeA9e6UPmi41WhwcXX9IcBgXdXAphM0cYiTQbmaWN1zXE/exec";
static std::string accountName() {
    auto account = GJAccountManager::sharedState();
    if (!account || account->m_accountID <= 0) return "";
    return std::string(account->m_username);
}
static std::string savedShares() { return Mod::get()->getSavedValue<std::string>("shares-v3", "[]"); }
static matjson::Value shares() { return matjson::parse(savedShares()).unwrapOr(matjson::Value::array()); }
static void saveShares(matjson::Value const& v) { Mod::get()->setSavedValue("shares-v3", v.dump()); }
class SharePopup : public Popup {
    Ref<GJGameLevel> m_level;
    TextInput* m_password = nullptr;
    TextInput* m_id = nullptr;
    TextInput* m_creator = nullptr;
    async::TaskHolder<web::WebResponse> m_redirect;
    async::TaskHolder<web::WebResponse> m_listener;
    bool m_busy = false;
    bool m_manage = false;
    bool m_autoSync = false;
    size_t m_index = 0;
    std::string m_action;
    std::string m_pendingPassword;
    CCLabelBMFont* m_info = nullptr;
    TextInput* m_new = nullptr;
    matjson::Value m_current;
    void refresh() {
        auto a = shares().asArray().unwrapOr(std::vector<matjson::Value>{});
        if (a.empty()) { m_current = matjson::Value(); m_info->setString("No shares on this device"); m_id->setString(""); m_creator->setString(""); m_password->setString(""); return; }
        m_index %= a.size(); m_current = a[m_index];
        m_info->setString((std::to_string(m_index+1)+" / "+std::to_string(a.size())+" - "+m_current["name"].asString().unwrapOr("")).c_str());
        m_id->setString(m_current["id"].asString().unwrapOr(""));
        m_creator->setString(m_current["creator"].asString().unwrapOr(""));
        m_password->setString(m_current["password"].asString().unwrapOr(""));
    }
    void next(CCObject*) { if (!m_busy) { ++m_index; refresh(); } }
    void copyID(CCObject*) { clipboard::write(m_id->getString()); }
    void copyPass(CCObject*) { clipboard::write(m_password->getString()); }
    void change(CCObject*) { manage("change"); }
    void remove(CCObject*) { geode::createQuickPopup("Delete share?", "This removes the shared copy from the server.", "Cancel", "Delete", [self = Ref<SharePopup>(this)](auto, bool yes) { if (yes) self->manage("delete"); }); }
    void sync(CCObject*) { manage("status"); }
    void manage(std::string action) {
        if (m_busy || shares().asArray().unwrapOr(std::vector<matjson::Value>{}).empty()) return;
        auto b = matjson::makeObject({{"protocol",3},{"action",action},{"id",m_current["id"]},{"owner",m_current["owner"]},{"newPassword",m_new->getString()},{"password",m_current["password"]}});
        m_pendingPassword = m_new->getString(); m_action = action; transmit(b);
    }

    void notify(std::string const& message) {
        FLAlertLayer::create("LevelShare", message, "OK")->show();
    }
    void send(CCObject*) {
        if (m_busy) return;
        auto password = m_password->getString();
        if (password.size() < 8 || password.size() > 128) {
            notify("Use a password of 8-128 characters."); return;
        }
        matjson::Value body = matjson::makeObject({{"action", m_level ? "upload" : "download"}, {"password", password}});
        auto creator = m_level ? accountName() : m_creator->getString();
        if (m_level && creator.empty()) { notify("Log in to your Geometry Dash account first."); return; }
        auto id = m_id ? m_id->getString() : "";
        if (creator.empty() || (!m_level && id.empty())) { notify("Enter all required fields."); return; }
        body["creator"] = creator;
        body["id"] = id;
        body["protocol"] = 3;
        if (m_level) {
            body["songID"] = m_level->m_songID;
            body["audioTrack"] = m_level->m_audioTrack;
            body["name"] = std::string(m_level->m_levelName);
            body["levelData"] = std::string(m_level->m_levelString);
        }
        if (m_level && (std::string(m_level->m_levelString).empty() || std::string(m_level->m_levelString).size() > 5 * 1024 * 1024)) { notify("Level is empty or too large."); return; }
        m_pendingPassword = password; m_action = m_level ? "upload" : "download";
        transmit(body);
    }
    void transmit(matjson::Value body) {
        if (m_action != "serverStatus" && accountName().empty()) { notify("Log in to Geometry Dash first."); return; }
        body["actor"] = accountName(); body["client"] = 5;
        m_busy = true;
        auto request = web::WebRequest();
        request.bodyJSON(body);
        request.followRedirects(false);
        m_listener.spawn(request.post(endpoint), [this](web::WebResponse res) {
            if (res.code() == 302 || res.code() == 303) {
                auto location = res.header("location");
                if (!location) { m_busy = false; notify("Missing redirect URL."); return; }
                std::string url(*location);
                if (!url.starts_with("https://script.googleusercontent.com/")) { m_busy = false; notify("Unexpected redirect. Check deployment access."); return; }
                auto next = web::WebRequest();
                next.followRedirects(false);
                m_redirect.spawn(next.get(url), [this](web::WebResponse response) { finish(response); });
                return;
            }
            finish(res);
        });
    }
    void finish(web::WebResponse res) {
            m_busy = false;
            auto parsed = res.json();
            if (!res.ok() || !parsed.isOk()) {
                notify("Server response failed. HTTP: " + std::to_string(res.code()) + ". Check GAS deployment and redirects."); return;
            }
            auto data = parsed.unwrap();
            if (!data["success"].asBool().unwrapOr(false)) {
                auto error = data["error"].asString().unwrapOr("Server error");
                if (m_manage && m_action == "delete" && error == "INVALID_CREDENTIALS") { manage("status"); return; }
                if (error == "INVALID_CREDENTIALS") notify(m_manage ? "Share ownership could not be verified. Local record kept." : "Share not found or creator, ID or password incorrect.");
                else if (error == "USER_BANNED") notify("Your LevelShare access is suspended. Contact the administrator.");
                else notify(error);
                m_autoSync = false; return;
            }
            if (m_action == "serverStatus") { notify("Server: " + data["status"].asString().unwrapOr("unknown") + "\n" + data["message"].asString().unwrapOr("")); return; }
            if (m_manage) {
                auto a = shares().asArray().unwrapOr(std::vector<matjson::Value>{});
                if (m_index < a.size()) {
                    bool missing = m_action == "status" && !data["exists"].asBool().unwrapOr(true);
                    if (m_action == "delete" || missing) a.erase(a.begin()+m_index);
                    else if (m_action == "status") { a[m_index]["name"] = data["name"]; if (!data["passwordValid"].asBool().unwrapOr(false)) a[m_index]["password"] = ""; }
                    else a[m_index]["password"] = m_pendingPassword;
                    saveShares(matjson::Value(a)); refresh();
                    if (missing) { m_autoSync = false; notify("Share no longer exists. Removed from My Shares."); return; }
                }
                if (!m_autoSync) notify("Updated successfully.");
                m_autoSync = false; return;
            }
            if (m_level) {
                auto a = shares().asArray().unwrapOr(std::vector<matjson::Value>{});
                a.push_back(matjson::makeObject({{"id",data["id"]},{"owner",data["owner"]},{"creator",data["creator"]},{"name",std::string(m_level->m_levelName)},{"password",m_pendingPassword}}));
                saveShares(matjson::Value(a));
                notify("Shared! ID: " + data["id"].asString().unwrapOr("") + "\nSaved in My Shares."); return;
            }
            auto item = data["level"];
            auto name = item["name"].asString().unwrapOr("");
            auto contents = item["levelData"].asString().unwrapOr("");
            if (name.empty() || contents.empty() || contents.size() > 5 * 1024 * 1024) { notify("Invalid level data."); return; }
            auto level = GameLevelManager::sharedState()->createNewLevel();
            if (!level) { notify("Could not create local level."); return; }
            level->m_levelName = name;
            level->m_levelString = contents;
            level->m_songID = item["songID"].asInt().unwrapOr(0);
            level->m_audioTrack = item["audioTrack"].asInt().unwrapOr(0);
            notify("Level imported. Open or reopen your Create list.");
    }
public:
    void autoSync() { m_autoSync = true; manage("status"); }
    void checkStatus() { m_action = "serverStatus"; transmit(matjson::makeObject({{"action","serverStatus"}})); }
    static SharePopup* management(size_t index = 0) {
        auto p = new SharePopup();
        if (!p->Popup::init(360.f, 285.f)) { delete p; return nullptr; }
        p->autorelease(); p->m_index = index; p->m_manage = true; p->setTitle("My Shares");
        p->m_info = CCLabelBMFont::create("", "bigFont.fnt"); p->m_info->setScale(.45f);
        p->m_mainLayer->addChildAtPosition(p->m_info, Anchor::Center, {0,95});
        p->m_id = TextInput::create(240.f,"ID"); p->m_creator = TextInput::create(240.f,"Creator");
        p->m_password = TextInput::create(240.f,"Password"); p->m_password->setPasswordMode(true); p->m_new = TextInput::create(240.f,"New password");
        p->m_mainLayer->addChildAtPosition(p->m_id,Anchor::Center,{0,62});
        p->m_mainLayer->addChildAtPosition(p->m_creator,Anchor::Center,{0,30});
        p->m_mainLayer->addChildAtPosition(p->m_password,Anchor::Center,{0,-2});
        p->m_mainLayer->addChildAtPosition(p->m_new,Anchor::Center,{0,-34});
        auto add = [&](char const* label, SEL_MenuHandler cb, float x, float y) { auto sp=ButtonSprite::create(label); sp->setScale(.45f); auto b=CCMenuItemSpriteExtra::create(sp,p,cb); p->m_buttonMenu->addChildAtPosition(b,Anchor::Center,{x,y}); };
        add("Copy ID",menu_selector(SharePopup::copyID),-105,-72); add("Copy Pass",menu_selector(SharePopup::copyPass),0,-72); add("Sync",menu_selector(SharePopup::sync),105,-72);
        add("Change Pass",menu_selector(SharePopup::change),-75,-105); add("Delete",menu_selector(SharePopup::remove),75,-105);
        p->refresh(); return p;
    }
    static SharePopup* create(GJGameLevel* level = nullptr) {
        if (level && accountName().empty()) {
            FLAlertLayer::create("LevelShare", "Log in to your Geometry Dash account first.", "OK")->show();
            return nullptr;
        }
        auto p = new SharePopup();
        if (!p->Popup::init(350.f, 270.f)) { delete p; return nullptr; }
        p->autorelease();
        p->m_level = level;
        p->setTitle(level ? "Share Level" : "Download Level");
        auto panel = CCLayerColor::create({24, 42, 100, 255}, 310.f, 190.f);
        panel->setPosition({20.f, 40.f});
        p->m_mainLayer->addChild(panel, -1);
        if (level) {
            auto label = CCLabelBMFont::create(("Account: " + accountName()).c_str(), "bigFont.fnt");
            label->setScale(.5f);
            p->m_mainLayer->addChildAtPosition(label, Anchor::Center, {0, 53});
        } else {
            p->m_creator = TextInput::create(260.f, "Original creator name");
            p->m_mainLayer->addChildAtPosition(p->m_creator, Anchor::Center, {0, 53});
        }
        if (!level) {
            p->m_id = TextInput::create(260.f, "Level ID");
            p->m_mainLayer->addChildAtPosition(p->m_id, Anchor::Center, {0, 15});
        }
        p->m_password = TextInput::create(260.f, "Password (8-128)");
        p->m_password->setPasswordMode(true);
        p->m_mainLayer->addChildAtPosition(p->m_password, Anchor::Center, {0, -23});
        auto sprite = ButtonSprite::create(level ? "Upload" : "Download");
        sprite->setScale(0.75f);
        auto button = CCMenuItemSpriteExtra::create(sprite, p, menu_selector(SharePopup::send));
        p->m_buttonMenu->addChildAtPosition(button, Anchor::Center, {0, -73});
        return p;
    }
};
class LevelPicker : public Popup {
    bool m_shares = false;
    std::vector<Ref<GJGameLevel>> m_levels;
    std::vector<std::string> m_shareIDs;
    void selectRow(CCObject* sender) {
        auto index = static_cast<size_t>(static_cast<CCNode*>(sender)->getTag());
        if (m_shares) {
            if (index >= m_shareIDs.size()) return;
            auto a = shares().asArray().unwrapOr(std::vector<matjson::Value>{});
            for (size_t i=0;i<a.size();++i) if (a[i]["id"].asString().unwrapOr("")==m_shareIDs[index]) { if(auto p=SharePopup::management(i)) { p->show(); p->autoSync(); } return; }
            FLAlertLayer::create("LevelShare", "Share removed. Reopen My Shares to refresh.", "OK")->show();
        }
        else if(index < m_levels.size()) { if(auto p=SharePopup::create(m_levels[index])) p->show(); }
    }
public:
    static LevelPicker* create(bool manage) {
        auto p=new LevelPicker(); if(!p->Popup::init(360.f,270.f)){delete p;return nullptr;} p->autorelease(); p->m_shares=manage; p->setTitle(manage?"My Shares":"Choose a Level");
        std::vector<std::string> names;
        if(manage){ for(auto const& r:shares().asArray().unwrapOr(std::vector<matjson::Value>{})) { names.push_back(r["name"].asString().unwrapOr("Unnamed")); p->m_shareIDs.push_back(r["id"].asString().unwrapOr("")); } }
        else { auto levels=LocalLevelManager::sharedState()->m_localLevels; if(levels) for(auto* level:CCArrayExt<GJGameLevel*>(levels)){p->m_levels.emplace_back(level);names.emplace_back(level->m_levelName);} }
        auto scroll=ScrollLayer::create({320.f,200.f}); scroll->setAnchorPoint({0.f,0.f}); scroll->ignoreAnchorPointForPosition(false); scroll->setPosition({20.f,25.f}); p->m_mainLayer->addChild(scroll);
        float height=std::max(200.f,static_cast<float>(names.size())*38.f); scroll->m_contentLayer->setContentSize({320.f,height});
        auto menu=CCMenu::create(); menu->setContentSize({320.f,height}); menu->setAnchorPoint({0.f,0.f}); menu->ignoreAnchorPointForPosition(false); menu->setPosition({0,0}); scroll->m_contentLayer->addChild(menu);
        for(size_t i=0;i<names.size();++i){auto name=names[i];if(name.size()>28)name=name.substr(0,25)+"...";auto sp=ButtonSprite::create(name.c_str());sp->setScale(std::min(.55f, 290.f / std::max(1.f, sp->getContentSize().width)));auto b=CCMenuItemSpriteExtra::create(sp,p,menu_selector(LevelPicker::selectRow));b->setTag(static_cast<int>(i));b->setPosition({160.f,height-19.f-38.f*i});menu->addChild(b);}
        if(names.empty()){auto label=CCLabelBMFont::create("No levels found","bigFont.fnt");label->setScale(.5f);label->setPosition({160,100});scroll->m_contentLayer->addChild(label);} scroll->scrollToTop();return p;
    }
};
class Hub : public Popup {
    Ref<GJGameLevel> m_level;
    void status(CCObject*) { if(auto p=SharePopup::create()) { p->show(); p->checkStatus(); } }
    void download(CCObject*) { if(auto p=SharePopup::create()) p->show(); }
    void upload(CCObject*) { if(m_level) { if(auto p=SharePopup::create(m_level)) p->show(); } else if(auto p=LevelPicker::create(false)) p->show(); }
    void manage(CCObject*) { if(auto p=LevelPicker::create(true)) p->show(); }
public:
    static Hub* create(GJGameLevel* level=nullptr) {
        auto p=new Hub(); if(!p->Popup::init(320.f,270.f)) { delete p; return nullptr; } p->autorelease(); p->m_level=level; p->setTitle("LevelShare");
        auto add=[&](char const* label,SEL_MenuHandler cb,float y){ auto sp=ButtonSprite::create(label); sp->setScale(.75f); auto b=CCMenuItemSpriteExtra::create(sp,p,cb); p->m_buttonMenu->addChildAtPosition(b,Anchor::Center,{0,y}); };
        add("Share",menu_selector(Hub::upload),60); add("Download",menu_selector(Hub::download),0); add("My Shares",menu_selector(Hub::manage),-60); return p;
    }
};
class $modify(LSCreator, CreatorLayer) {
    bool init() {
        if (!CreatorLayer::init()) return false;
        auto menu = CCMenu::create();
        menu->setID("levelshare-menu"_spr);
        auto sprite = ButtonSprite::create("LevelShare");
        sprite->setScale(0.40f);
        auto button = CCMenuItemSpriteExtra::create(sprite, this, menu_selector(LSCreator::openShare));
        menu->addChild(button);
        auto size = CCDirector::sharedDirector()->getWinSize();
        menu->setPosition({size.width / 2.f, 13.f});
        menu->setZOrder(100);
        addChild(menu); return true;
    }
    void openShare(CCObject*) { if (auto p = Hub::create()) p->show(); }
};
class $modify(LSEdit, EditLevelLayer) {
    bool init(GJGameLevel* level) {
        if (!EditLevelLayer::init(level)) return false;
        auto menu = CCMenu::create();
        menu->setID("levelshare-upload-menu"_spr);
        auto sprite = ButtonSprite::create("LevelShare");
        sprite->setScale(0.40f);
        auto button = CCMenuItemSpriteExtra::create(sprite, this, menu_selector(LSEdit::openShare));
        menu->addChild(button);
        auto size = CCDirector::sharedDirector()->getWinSize();
        menu->setPosition({size.width - 55.f, size.height - 70.f});
        menu->setZOrder(100);
        addChild(menu); return true;
    }
    void openShare(CCObject*) { if (auto p = Hub::create(m_level)) p->show(); }
};
