// Frame Counter - a Geode mod for Geometry Dash 2.2081
//
// Shows, while playing a level:
//   Tick   - the physics tick of the attempt (GJGameState::m_currentProgress).
//            GD 2.2 runs physics at 240 ticks/s; this is the "frame" bots use,
//            and it is restored correctly when loading a practice checkpoint.
//   Frame  - rendered frames since the attempt / practice respawn started.
//   Time   - in-level time of the attempt (GJGameState::m_levelTime).
//   Died   - the tick of your most recent death (kept after respawning).

#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>

using namespace geode::prelude;

namespace {
    struct Config {
        bool enabled = true;
        bool showTicks = true;
        bool showFrames = false;
        bool showTime = false;
        bool showDeath = true;
        bool practiceOnly = false;
        bool singleLine = false;
        std::string position = "Bottom Left";
        std::string font = "Big Font";
        float scale = 0.4f;
        GLubyte opacity = 180;
        ccColor3B color = {255, 255, 255};
    };

    Config readConfig() {
        auto mod = Mod::get();
        Config c;
        c.enabled      = mod->getSettingValue<bool>("enabled");
        c.showTicks    = mod->getSettingValue<bool>("show-ticks");
        c.showFrames   = mod->getSettingValue<bool>("show-frames");
        c.showTime     = mod->getSettingValue<bool>("show-time");
        c.showDeath    = mod->getSettingValue<bool>("show-death");
        c.practiceOnly = mod->getSettingValue<bool>("practice-only");
        c.singleLine   = mod->getSettingValue<bool>("single-line");
        c.position     = mod->getSettingValue<std::string>("position");
        c.font         = mod->getSettingValue<std::string>("font");
        c.scale        = static_cast<float>(mod->getSettingValue<double>("scale"));
        c.opacity      = static_cast<GLubyte>(
            std::clamp<int64_t>(mod->getSettingValue<int64_t>("opacity"), 0, 255)
        );
        c.color        = mod->getSettingValue<ccColor3B>("color");
        return c;
    }

    char const* fontFile(std::string const& name) {
        if (name == "Chat Font") return "chatFont.fnt";
        if (name == "Gold Font") return "goldFont.fnt";
        return "bigFont.fnt";
    }
}

class FrameCounterNode : public CCNode {
protected:
    CCLabelBMFont* m_label = nullptr;
    Config m_config;
    std::string m_fontFile;
    std::string m_lastText;
    float m_settingsTimer = 0.f;
    unsigned long long m_renderFrames = 0;
    std::optional<unsigned int> m_lastDeathTick;
    bool m_diedThisAttempt = false;

    bool init() override {
        if (!CCNode::init()) return false;
        this->setID("frame-counter"_spr);

        m_config = readConfig();
        m_fontFile = fontFile(m_config.font);
        m_label = CCLabelBMFont::create("", m_fontFile.c_str());
        this->addChild(m_label);

        this->applyConfig();
        this->scheduleUpdate();
        return true;
    }

    void applyConfig() {
        auto win = CCDirector::get()->getWinSize();
        constexpr float margin = 4.f;

        CCPoint anchor = CCPoint(0.f, 0.f);
        CCPoint pos = CCPoint(margin, margin);
        CCTextAlignment align = kCCTextAlignmentLeft;

        if (m_config.position == "Top Left") {
            anchor = CCPoint(0.f, 1.f);
            pos = CCPoint(margin, win.height - margin);
        } else if (m_config.position == "Top Right") {
            anchor = CCPoint(1.f, 1.f);
            pos = CCPoint(win.width - margin, win.height - margin);
            align = kCCTextAlignmentRight;
        } else if (m_config.position == "Bottom Right") {
            anchor = CCPoint(1.f, 0.f);
            pos = CCPoint(win.width - margin, margin);
            align = kCCTextAlignmentRight;
        }

        std::string wanted = fontFile(m_config.font);
        if (wanted != m_fontFile) {
            m_label->setFntFile(wanted.c_str());
            m_fontFile = wanted;
        }

        m_label->setAnchorPoint(anchor);
        m_label->setPosition(pos);
        m_label->setAlignment(align);
        m_label->setScale(m_config.scale);
        m_label->setOpacity(m_config.opacity);
        m_label->setColor(m_config.color);

        // force the text to be rebuilt with the new settings
        m_lastText.clear();
    }

public:
    static FrameCounterNode* create() {
        auto ret = new FrameCounterNode();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    // Called after PlayLayer::resetLevel (new attempt or practice respawn)
    void onReset() {
        m_renderFrames = 0;
        m_diedThisAttempt = false;
    }

    // Called when a player actually dies
    void onDeath(unsigned int tick) {
        if (m_diedThisAttempt) return; // dual mode can call this twice
        m_diedThisAttempt = true;
        m_lastDeathTick = tick;
    }

    void update(float dt) override {
        auto pl = PlayLayer::get();
        if (!pl) return;

        // Re-read settings twice a second so changes from the
        // pause-menu mod settings show up without restarting the level.
        m_settingsTimer += dt;
        if (m_settingsTimer >= 0.5f) {
            m_settingsTimer = 0.f;
            m_config = readConfig();
            this->applyConfig();
        }

        bool anyLine = m_config.showTicks || m_config.showFrames ||
                       m_config.showTime || m_config.showDeath;
        bool visible = m_config.enabled && anyLine &&
                       (!m_config.practiceOnly || pl->m_isPracticeMode);
        this->setVisible(visible);

        bool playerAlive = pl->m_player1 && !pl->m_player1->m_isDead;
        if (!pl->m_isPaused && playerAlive && !pl->m_hasCompletedLevel) {
            ++m_renderFrames;
        }

        if (!visible) return;

        std::string text;
        auto addLine = [&](std::string const& line) {
            if (!text.empty()) text += m_config.singleLine ? "   " : "\n";
            text += line;
        };

        char buf[64];
        if (m_config.showTicks) {
            std::snprintf(buf, sizeof(buf), "Tick: %u", pl->m_gameState.m_currentProgress);
            addLine(buf);
        }
        if (m_config.showFrames) {
            std::snprintf(buf, sizeof(buf), "Frame: %llu", m_renderFrames);
            addLine(buf);
        }
        if (m_config.showTime) {
            std::snprintf(buf, sizeof(buf), "Time: %.3fs", pl->m_gameState.m_levelTime);
            addLine(buf);
        }
        if (m_config.showDeath) {
            if (m_lastDeathTick) {
                std::snprintf(buf, sizeof(buf), "Died: %u", *m_lastDeathTick);
            } else {
                std::snprintf(buf, sizeof(buf), "Died: -");
            }
            addLine(buf);
        }

        if (text != m_lastText) {
            m_label->setString(text.c_str());
            m_lastText = text;
        }
    }
};

class $modify(FrameCounterPlayLayer, PlayLayer) {
    struct Fields {
        FrameCounterNode* counter = nullptr;
    };

    bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
        if (!PlayLayer::init(level, useReplay, dontCreateObjects)) return false;

        if (auto node = FrameCounterNode::create()) {
            // high z-order so it draws above the level and the progress bar
            this->addChild(node, 1000);
            m_fields->counter = node;
        }
        return true;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        if (m_fields->counter) m_fields->counter->onReset();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);

        // GD calls destroyPlayer with an invisible "anticheat spike" at the
        // start of every attempt; that isn't a real death.
        if (object == m_anticheatSpike) return;

        // Only count it if the player really died (noclip etc. can prevent it).
        if (player && player->m_isDead && m_fields->counter) {
            m_fields->counter->onDeath(m_gameState.m_currentProgress);
        }
    }
};
