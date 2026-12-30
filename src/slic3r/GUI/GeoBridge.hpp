#ifndef slic3r_GUI_GeoBridge_hpp_
#define slic3r_GUI_GeoBridge_hpp_

#include <string>

#include <boost/filesystem/path.hpp>
#include <nlohmann/json.hpp>
#include <wx/event.h>
#include <wx/timer.h>

namespace Slic3r { namespace GUI {

// Lets the Geo Slicer connector for Claude steer this window.
// Requests are JSON files in <data dir>/geo-bro/ind, answers are written to <data dir>/geo-bro/ud.
// There is no network port, and there is no command that starts a print. A finished print can be opened
// in Bambu Connect or Bambu Studio, where the user starts it.
class GeoBridge : public wxEvtHandler
{
public:
    GeoBridge();
    ~GeoBridge() override;

    // Puts the models of a file on the current plate. Returns how many objects were added.
    static size_t load_model(const boost::filesystem::path &file, bool spiral, double waves = 0.);

private:
    void           on_timer(wxTimerEvent &evt);
    nlohmann::json handle(const nlohmann::json &req);

    boost::filesystem::path m_in, m_out;
    wxTimer                 m_timer;
    bool                    m_busy { false };
};

}} // namespace Slic3r::GUI

#endif
