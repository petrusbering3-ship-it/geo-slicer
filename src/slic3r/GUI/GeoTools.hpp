#ifndef slic3r_GUI_GeoTools_hpp_
#define slic3r_GUI_GeoTools_hpp_

#include <ctime>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <boost/filesystem/path.hpp>

#include <wx/geometry.h>
#include <wx/panel.h>
#include <wx/timer.h>
#include <wx/webview.h>

#include "GUI_Utils.hpp"

namespace Slic3r { namespace GUI {

class Tab;

// The menu behind the vase icon in the toolbar. The page in resources/web/geo makes the shape,
// and this window puts it on the plate.
class GeoVaseDialog : public DPIDialog
{
public:
    explicit GeoVaseDialog(wxWindow *parent);

    // Shows the window, or brings it to the front.
    void Popup();

protected:
    void on_dpi_changed(const wxRect &suggested_rect) override;

private:
    void set_min_size();
    void on_message(wxWebViewEvent &evt);
    void on_navigating(wxWebViewEvent &evt);
    void add_shape(const std::string &name, const std::string &stl_base64, double waves);
    void reply(const std::string &text, bool ok);

    wxWebView *m_browser { nullptr };
};

// The real websites with models, as a tab. Their "open in slicer" and download buttons lead to the plate.
// The pages are told that this is Geo Slicer, and the user signs in on the site itself.
class GeoModels : public wxPanel
{
public:
    explicit GeoModels(wxWindow *parent);
    bool Show(bool show = true) override;

private:
    void open();
    void on_navigating(wxWebViewEvent &evt);
    void on_new_window(wxWebViewEvent &evt);
    void open_link(const std::string &link);
    void put_on_plate(const boost::filesystem::path &file);
    void watch_downloads();

    wxWebView                        *m_browser { nullptr };
    wxTimer                           m_timer;
    std::time_t                       m_since { 0 };
    std::set<std::wstring>            m_known;
    std::pair<std::wstring, uintmax_t> m_growing;
    bool                              m_asking { false };
};

// Hands the sliced plate to Bambu Connect, Bambu Lab's own program for prints from other slicers.
// The print is checked and started there, never from here.
void geo_send_to_bambu_connect();

// A picture of the layers in the model on the plate, for the settings as they are right now.
class GeoAxisPreview : public wxWindow
{
public:
    explicit GeoAxisPreview(wxWindow *parent);

private:
    void check();
    void paint();

    struct Line { std::vector<wxPoint2DDouble> points; };
    wxTimer           m_timer;
    std::string       m_seen;   // what the picture shows, to see when it is out of date
    std::vector<Line> m_lines;  // in mm, along the cut and up
    wxString          m_text;
    double            m_width { 0. }, m_height { 0. };
};

// Opens the sliced plate in the real Bambu Studio, which has the login, the camera and the printer.
void geo_open_in_bambu_studio();

// Checks the model on the plate, tells what curved layers can do for it, and offers to turn them on.
void geo_detect_axis(Tab *tab);

}} // namespace Slic3r::GUI

#endif
