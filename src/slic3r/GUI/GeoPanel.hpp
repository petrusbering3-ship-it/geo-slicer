#ifndef slic3r_GUI_GeoPanel_hpp_
#define slic3r_GUI_GeoPanel_hpp_

#include <string>

#include <wx/panel.h>
#include <wx/webview.h>

namespace Slic3r { namespace GUI {

// Geo Slicer's own tab: vases, text, picture reliefs and basic shapes.
// The shapes are made by resources/web/geo in a local web view and put on the current plate.
class GeoPanel : public wxPanel
{
public:
    explicit GeoPanel(wxWindow *parent);
    ~GeoPanel() override = default;

private:
    void on_message(wxWebViewEvent &evt);
    void on_navigating(wxWebViewEvent &evt);
    void add_shape(const std::string &name, const std::string &stl_base64, bool spiral);
    void reply(const std::string &text, bool ok);

    wxWebView *m_browser { nullptr };
};

}} // namespace Slic3r::GUI

#endif
