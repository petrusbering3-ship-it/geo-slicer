#ifndef slic3r_GUI_GeoTools_hpp_
#define slic3r_GUI_GeoTools_hpp_

#include <string>

#include <wx/panel.h>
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

// MakerWorld's own website, as a tab. Its "open" button puts the model on the plate.
// The page is told that this is Geo Slicer, and the user signs in on the site itself.
class GeoMakerWorld : public wxPanel
{
public:
    explicit GeoMakerWorld(wxWindow *parent);
    bool Show(bool show = true) override;

private:
    void open();
    void on_navigating(wxWebViewEvent &evt);
    void on_new_window(wxWebViewEvent &evt);

    wxWebView *m_browser { nullptr };
};

// Hands the sliced plate to Bambu Connect, Bambu Lab's own program for prints from other slicers.
// The print is checked and started there, never from here.
void geo_send_to_bambu_connect();

// Checks the model on the plate, tells what curved layers can do for it, and offers to turn them on.
void geo_detect_axis(Tab *tab);

}} // namespace Slic3r::GUI

#endif
