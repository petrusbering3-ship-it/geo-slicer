#include "GeoPanel.hpp"

#include <vector>

#include <boost/beast/core/detail/base64.hpp>
#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>

#include <nlohmann/json.hpp>

#include <wx/sizer.h>

#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Utils.hpp"

#include "GUI.hpp"
#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "Plater.hpp"
#include "Tab.hpp"
#include "Widgets/WebView.hpp"

namespace Slic3r { namespace GUI {

// Largest STL the tab may send, decoded.
static constexpr size_t GEO_MAX_STL = 200 * 1024 * 1024;

GeoPanel::GeoPanel(wxWindow *parent) : wxPanel(parent, wxID_ANY)
{
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    const wxString url = wxString::Format("file://%s/web/geo/index.html", from_u8(resources_dir()));
    m_browser = WebView::CreateWebView(this, url);
    if (m_browser == nullptr) {
        BOOST_LOG_TRIVIAL(error) << "GeoPanel: could not create the web view";
        SetSizer(sizer);
        return;
    }
    sizer->Add(m_browser, 1, wxEXPAND);
    SetSizer(sizer);

    Bind(wxEVT_WEBVIEW_SCRIPT_MESSAGE_RECEIVED, &GeoPanel::on_message, this, m_browser->GetId());
    Bind(wxEVT_WEBVIEW_NAVIGATING, &GeoPanel::on_navigating, this, m_browser->GetId());
}

// The page is local and has no links out. Refuse anything else, since it can put files on the plate.
void GeoPanel::on_navigating(wxWebViewEvent &evt)
{
    const wxString url = evt.GetURL().Lower();
    if (!url.StartsWith("file:") && !url.StartsWith("about:blank"))
        evt.Veto();
}

void GeoPanel::on_message(wxWebViewEvent &evt)
{
    try {
        const std::string    text = evt.GetString().ToUTF8().data();
        const nlohmann::json msg  = nlohmann::json::parse(text);
        if (msg.value("command", std::string()) != "geo_add")
            return;
        // Leave the web view's callback before touching the plate: loading may open dialogs.
        const std::string name   = msg.value("name", std::string("Geo"));
        const std::string stl    = msg.value("stl", std::string());
        const bool        spiral = msg.value("spiral", false);
        CallAfter([this, name, stl, spiral]() { add_shape(name, stl, spiral); });
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "GeoPanel: bad message: " << e.what();
    }
}

void GeoPanel::add_shape(const std::string &name, const std::string &stl_base64, bool spiral)
{
    namespace b64 = boost::beast::detail::base64;
    namespace fs  = boost::filesystem;

    Plater *plater = wxGetApp().plater();
    if (plater == nullptr || stl_base64.empty() || stl_base64.size() / 4 * 3 > GEO_MAX_STL) {
        reply("Formen kunne ikke sendes.", false);
        return;
    }

    try {
        std::vector<char> data(b64::decoded_size(stl_base64.size()));
        const auto        res = b64::decode(data.data(), stl_base64.data(), stl_base64.size());
        data.resize(res.first);
        // Binary STL: an 80 byte header, a count and 50 bytes for each triangle.
        if (data.size() < 134 || (data.size() - 84) % 50 != 0) {
            reply("Formen er ikke en rigtig STL.", false);
            return;
        }

        // The file name becomes the object's name, so keep only characters that are safe in a path.
        std::string safe;
        for (const unsigned char c : name) {
            if (c < 32 || std::string("<>:\"/\\|?*.").find(char(c)) != std::string::npos)
                continue;
            safe += char(c);
            if (safe.size() >= 60 && (c & 0x80) == 0)
                break;
        }
        if (safe.empty())
            safe = "Geo";

        const fs::path dir = fs::temp_directory_path() / fs::unique_path("geo-slicer-%%%%-%%%%");
        fs::create_directories(dir);
        const fs::path file = dir / fs::path(from_u8(safe + ".stl").ToStdWstring());
        {
            boost::nowide::ofstream out(file.string(), std::ios::binary);
            out.write(data.data(), std::streamsize(data.size()));
            if (!out.good()) {
                reply("Formen kunne ikke gemmes.", false);
                return;
            }
        }

        const std::vector<size_t> added = plater->load_files(std::vector<fs::path>{file}, LoadStrategy::LoadModel);
        boost::system::error_code ec;
        fs::remove_all(dir, ec);
        if (added.empty()) {
            reply("Formen kom ikke ind på pladen.", false);
            return;
        }

        if (spiral) {
            if (Tab *tab = wxGetApp().get_tab(Preset::TYPE_PRINT)) {
                DynamicPrintConfig conf = wxGetApp().preset_bundle->prints.get_edited_preset().config;
                conf.set_key_value("spiral_mode", new ConfigOptionBool(true));
                tab->load_config(conf);
            }
        }

        reply("Sat på pladen.", true);
        if (wxGetApp().mainframe != nullptr)
            wxGetApp().mainframe->select_tab(size_t(MainFrame::tp3DEditor));
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "GeoPanel: could not add shape: " << e.what();
        reply("Noget gik galt. Prøv igen.", false);
    }
}

void GeoPanel::reply(const std::string &text, bool ok)
{
    if (m_browser == nullptr)
        return;
    const nlohmann::json msg = {{"text", text}, {"ok", ok}};
    WebView::RunScript(m_browser, from_u8("window.geoSvar && window.geoSvar(" + msg.dump() + ")"));
}

}} // namespace Slic3r::GUI
