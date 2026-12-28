#ifndef slic3r_GUI_GeoPanel_hpp_
#define slic3r_GUI_GeoPanel_hpp_

#include <string>

#include <wx/panel.h>
#include <wx/webview.h>

#include "GeoBridge.hpp"

namespace Slic3r { namespace GUI {

// Geo Slicer's own tab: vases, and our own slicer with bent layers.
// Everything is calculated by resources/web/geo in a local web view.
class GeoPanel : public wxPanel
{
public:
    explicit GeoPanel(wxWindow *parent);
    ~GeoPanel() override = default;

private:
    void on_message(wxWebViewEvent &evt);
    void on_navigating(wxWebViewEvent &evt);
    void add_shape(const std::string &name, const std::string &stl_base64, bool spiral);
    void send_plate();
    void save_file(const std::string &name, const std::string &base64);
    void reply(const std::string &text, bool ok);

    wxWebView *m_browser { nullptr };
    GeoBridge  m_bridge;
};

}} // namespace Slic3r::GUI

#endif
