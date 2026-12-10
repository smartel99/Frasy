/**
 ******************************************************************************
 * @addtogroup main_application_layer
 * @{
 * @file    main_application_layer.h
 * @author  Samuel Martel
 * @brief   Header for the MainApplicationLayer module.
 *
 * @date 9/23/2020 9:32:55 AM
 *
 ******************************************************************************
 */
#ifndef FRASY_SRC_LAYERS_MAIN_APPLICATION_LAYER_H
#    define FRASY_SRC_LAYERS_MAIN_APPLICATION_LAYER_H

/*****************************************************************************/
/* Includes */
#    include "admin_menu.h"
#    include "can_open_viewer.h"
#    include "device_viewer.h"
#    include "impedance_analyzer.h"
#    include "log_window.h"
#    include "mcp_http_server_layer.h"
#    include "result_analyzer.h"
#    include "result_viewer.h"
#    include "test_viewer.h"
#    include "utils/communication/can_open/can_open.h"
#    include "utils/lua/orchestrator/orchestrator.h"
#    include "utils/run_owner.h"

#    include <Brigerad.h>
#    include <Brigerad/Renderer/Texture.h>

#    include <functional>
#    include <memory>
#    include <optional>
#    include <vector>


/*****************************************************************************/
/* Exported defines */


/*****************************************************************************/
/* Exported macro */


/*****************************************************************************/
/* Exported types */
namespace Frasy {
class LogWindow;

class MainApplicationLayer : public Brigerad::Layer, public TestViewer::Interface {
public:
    MainApplicationLayer()                                       = default;
    MainApplicationLayer(const MainApplicationLayer&)            = delete;
    MainApplicationLayer& operator=(const MainApplicationLayer&) = delete;
    MainApplicationLayer(MainApplicationLayer&&)                 = delete;
    MainApplicationLayer& operator=(MainApplicationLayer&&)      = delete;

    ~MainApplicationLayer() override = default;

    void onAttach() override;
    void onDetach() override;

    void onUpdate(Brigerad::Timestep ts) override;
    void onImGuiRender() final;
    void onEvent(Brigerad::Event& e) override;

protected:
    virtual void renderControlRoom() {}

    virtual void makeLogWindowVisible();
    virtual void makeDeviceViewerVisible();
    virtual void makeCanOpenViewerVisible();
    virtual void makeResultViewerVisible();
    virtual void makeResultAnalyzerVisible();
    virtual void makeTestViewerVisible();
    virtual void makeImpedanceAnalyzerVisible();
    virtual void appendToMainTabBar() {}

    /// Get the currently active product name. Override in derived class.
    [[nodiscard]] virtual std::string getActiveProduct() const { return ""; }

    /// Load a product by name. Override in derived class. Returns true on success.
    virtual bool loadProduct(const std::string& /*name*/) { return false; }

    /// Get references to the orchestrator and CanOpen (for MCP layer integration).
    [[nodiscard]] Lua::Orchestrator& getOrchestrator() { return m_orchestrator; }
    [[nodiscard]] CanOpen::CanOpen&  getCanOpen() { return m_canOpen; }

    /// True while admin mode is unlocked, to gate setup features (test selection, debug options). UI thread only.
    [[nodiscard]] bool isAdminMode() const { return m_adminMode && m_adminMode->IsUnlocked(); }
    /**
     * Asks for the admin password unless unlocked, then calls @p onUnlock on the UI thread, outside any window, from
     * this frame's or the next frame's render. A cancelled prompt drops it; a second request replaces it. UI thread only,
     * after onAttach().
     */
    void requestAdminMode(std::function<void()> onUnlock = {});

    void renderAbout();
    void renderProfiler();
    void renderProfilerTable(const std::thread::id& id, const ProfilerDetails& details);
    void renderProfilerTableRow(const ProfileEvent& event, float totalTime, float indent = 0.0f);
    void renderProfilerGraphs();

private:
    void generate() override;
    void setTestEnable(const std::string& sequence, const std::string& test, bool enable) override;
    void setSequenceEnable(const std::string& sequence, bool enable) override;

protected:
    bool m_renderAbout    = false;
    bool m_renderProfiler = false;
    bool m_noMove         = true;

    std::unique_ptr<LogWindow>            m_logWindow         = nullptr;
    std::unique_ptr<DeviceViewer>         m_deviceViewer      = nullptr;
    std::unique_ptr<CanOpenViewer::Layer> m_canOpenViewer     = nullptr;
    std::unique_ptr<ResultViewer>         m_resultViewer      = nullptr;
    std::unique_ptr<ResultAnalyzer>       m_resultAnalyzer    = nullptr;
    std::unique_ptr<TestViewer>           m_testViewer        = nullptr;
    std::unique_ptr<ImpedanceAnalyzer>    m_impedanceAnalyzer = nullptr;

    Brigerad::Ref<Brigerad::Texture2D> m_run;
    Brigerad::Ref<Brigerad::Texture2D> m_runWarn;
    Brigerad::Ref<Brigerad::Texture2D> m_pass;
    Brigerad::Ref<Brigerad::Texture2D> m_fail;
    Brigerad::Ref<Brigerad::Texture2D> m_incompletePass;
    Brigerad::Ref<Brigerad::Texture2D> m_incompleteFail;
    Brigerad::Ref<Brigerad::Texture2D> m_error;
    Brigerad::Ref<Brigerad::Texture2D> m_testing;
    Brigerad::Ref<Brigerad::Texture2D> m_waiting;
    Brigerad::Ref<Brigerad::Texture2D> m_idle;
    Brigerad::Ref<Brigerad::Texture2D> m_disabled;
    Brigerad::Ref<Brigerad::Texture2D> m_abort;

    CanOpen::CanOpen  m_canOpen;
    Lua::Orchestrator m_orchestrator;

    /// MCP HTTP server layer (created when --mcp-port is specified).
    std::unique_ptr<McpHttpServerLayer> m_mcpHttpServer;

private:
    struct ProfileEventInfo {
        std::string         windowName;
        const ProfileEvent* event  = nullptr;
        bool                render = true;
        //! When true, renders markers as sample. When false, renders them properly in time.
        bool displayAsSamples = true;
    };

    std::vector<ProfileEventInfo> m_profileGraphPopups;
    void                          PresetControlRoomOptions();
    void                          handleResultAnalyserPopup();
    bool                          m_wasRunning = false;
    std::optional<AdminMode>      m_adminMode;
    std::unique_ptr<AdminMenu>    m_adminMenu;

    void DumpProfileEvents();
};
}    // namespace Frasy
/*****************************************************************************/
/* Exported functions */


/* Have a wonderful day :) */
#endif /* FRASY_SRC_LAYERS_MAIN_APPLICATION_LAYER_H */
/**
 * @}
 */
/****** END OF FILE ******/
