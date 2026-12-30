#ifndef slic3r_GUI_GeoPrints_hpp_
#define slic3r_GUI_GeoPrints_hpp_

#include <set>
#include <string>

#include <boost/filesystem/path.hpp>
#include <nlohmann/json.hpp>

#include <wx/panel.h>
#include <wx/timer.h>
#include <wx/webview.h>

namespace Slic3r { namespace GUI {

// Where a finished print goes. Auto takes the program that was used last, or the one that is installed.
enum class GeoTarget { Auto, Connect, Studio, Queue };

// The tab "Prints": every print that was handed on from here, and a queue of the next ones.
// It also does the one-click print: slice, check, save, and open the file in Bambu Connect or Bambu Studio.
// The print itself is always started by the user in that program, never from here.
class GeoPrints : public wxPanel
{
public:
    explicit GeoPrints(wxWindow *parent);
    bool Show(bool show = true) override;

    // Slices the plate if that is needed, checks it and hands it on.
    void start(GeoTarget target);

    // For the connector: hands on a plate that is sliced already, and never opens a dialog.
    // With warnings it only does so if they have been accepted. Throws with a reason if it cannot be done.
    nlohmann::json hand_on(const std::string &where, bool accept_warnings);
    nlohmann::json list() const { return {{"prints", m_prints}, {"queue", m_queue}}; }

private:
    void        open();
    void        on_message(wxWebViewEvent &evt);
    void        on_navigating(wxWebViewEvent &evt);
    void        command(const std::string &what, const std::string &id, int index);
    void        wait();
    void        finish();
    std::string store();
    bool        send(const std::string &id, GeoTarget target);
    void        next();
    void        remove(const std::string &id);
    void        load();
    void        save();
    void        refresh();

    nlohmann::json *find(const std::string &id);

    wxWebView              *m_browser { nullptr };
    bool                    m_ready { false };
    boost::filesystem::path m_dir;
    nlohmann::json          m_prints = nlohmann::json::array(); // the newest first
    nlohmann::json          m_queue  = nlohmann::json::array(); // ids
    std::set<std::string>   m_pictures;                         // the page has these already
    std::string             m_last_key, m_last_id;              // the same slicing is saved only once

    wxTimer   m_timer;
    GeoTarget m_target { GeoTarget::Auto };
    int       m_plate { -1 };
    int       m_idle { 0 };
    bool      m_busy { false };
};

// The same from anywhere in the program.
void geo_print(GeoTarget target);

}} // namespace Slic3r::GUI

#endif
