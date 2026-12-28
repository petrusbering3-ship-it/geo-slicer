#include "GeoPanel.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

#include <boost/beast/core/detail/base64.hpp>
#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>

#include <nlohmann/json.hpp>

#include <wx/filedlg.h>
#include <wx/sizer.h>

#include "libslic3r/Model.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/Utils.hpp"

#include "GUI.hpp"
#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "Plater.hpp"
#include "Widgets/WebView.hpp"

namespace Slic3r { namespace GUI {

// Largest STL the tab may send, decoded.
static constexpr size_t GEO_MAX_STL = 200 * 1024 * 1024;

// Keep only characters that are safe in a file name.
static std::string safe_name(const std::string &name)
{
    std::string safe;
    for (const unsigned char c : name) {
        if (c < 32 || std::strchr("<>:\"/\\|?*.", c) != nullptr)
            continue;
        if (safe.size() >= 60 && (c & 0xC0) != 0x80)
            break;
        safe += char(c);
    }
    return safe.empty() ? "Geo" : safe;
}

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
        const std::string    cmd  = msg.value("command", std::string());
        if (cmd == "geo_plate") {
            CallAfter([this]() { send_plate(); });
            return;
        }
        if (cmd == "geo_save") {
            const std::string file = msg.value("name", std::string("Geo")), data = msg.value("data", std::string());
            CallAfter([this, file, data]() { save_file(file, data); });
            return;
        }
        if (cmd != "geo_add")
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

        // The file name becomes the object's name.
        const std::string safe = safe_name(name);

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

        const size_t              added = GeoBridge::load_model(file, spiral);
        boost::system::error_code ec;
        fs::remove_all(dir, ec);
        if (added == 0) {
            reply("Formen kom ikke ind på pladen.", false);
            return;
        }

        reply("Sat på pladen.", true);
        if (wxGetApp().mainframe != nullptr)
            wxGetApp().mainframe->select_tab(size_t(MainFrame::tp3DEditor));
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "GeoPanel: could not add shape: " << e.what();
        reply("Noget gik galt. Prøv igen.", false);
    }
}

// Sends the models on the plate to the page as one binary STL, in pieces.
void GeoPanel::send_plate()
{
    Plater *plater = wxGetApp().plater();
    if (plater == nullptr || plater->model().objects.empty()) {
        reply("Pladen er tom. Sæt en model på den først.", false);
        return;
    }
    const TriangleMesh          mesh = plater->model().mesh();
    const indexed_triangle_set &its  = mesh.its;
    if (its.indices.empty() || its.indices.size() > 1500000) {
        reply("Modellen har for mange trekanter til Geo.", false);
        return;
    }
    std::vector<char> data(84 + its.indices.size() * 50, 0);
    const uint32_t    count = uint32_t(its.indices.size());
    std::memcpy(data.data() + 80, &count, 4);
    char *out = data.data() + 84;
    for (const auto &face : its.indices) {
        for (int i = 0; i < 3; ++i) {
            const auto &v      = its.vertices[size_t(face[i])];
            const float xyz[3] = {float(v.x()), float(v.y()), float(v.z())};
            std::memcpy(out + 12 + i * 12, xyz, 12);
        }
        out += 50;
    }

    namespace b64 = boost::beast::detail::base64;
    const size_t      piece = 3 * 1024 * 1024; // a multiple of 3, so every piece is base64 on its own
    const size_t      total = (data.size() + piece - 1) / piece;
    const std::string name  = plater->model().objects.size() == 1 ? plater->model().objects.front()->name : std::string("Plade");
    for (size_t i = 0; i < total; ++i) {
        const size_t from = i * piece, size = std::min(piece, data.size() - from);
        std::string  text(b64::encoded_size(size), '\0');
        text.resize(b64::encode(&text[0], data.data() + from, size));
        const nlohmann::json msg = {{"del", i}, {"af", total}, {"name", name}, {"data", text}};
        WebView::RunScript(m_browser, from_u8("window.geoSvar(" + msg.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + ")"));
    }
}

void GeoPanel::save_file(const std::string &name, const std::string &base64)
{
    namespace b64 = boost::beast::detail::base64;
    if (base64.empty() || base64.size() / 4 * 3 > GEO_MAX_STL) {
        reply("Filen kunne ikke gemmes.", false);
        return;
    }
    std::vector<char> data(b64::decoded_size(base64.size()));
    data.resize(b64::decode(data.data(), base64.data(), base64.size()).first);
    if (data.size() < 4 || data[0] != 'P' || data[1] != 'K') {
        reply("Filen er ikke rigtig.", false);
        return;
    }
    wxFileDialog dialog(this, from_u8("Gem til microSD"), wxEmptyString, from_u8(safe_name(name) + ".gcode.3mf"), "G-code 3MF (*.gcode.3mf)|*.gcode.3mf",
                        wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dialog.ShowModal() != wxID_OK) {
        reply("Ikke gemt.", false);
        return;
    }
    wxString path = dialog.GetPath();
    if (!path.Lower().EndsWith(".gcode.3mf"))
        path += ".gcode.3mf";
    boost::nowide::ofstream out(into_u8(path), std::ios::binary);
    out.write(data.data(), std::streamsize(data.size()));
    out.close();
    reply(out.good() ? "Gemt." : "Filen kunne ikke gemmes.", out.good());
}

void GeoPanel::reply(const std::string &text, bool ok)
{
    if (m_browser == nullptr)
        return;
    const nlohmann::json msg = {{"text", text}, {"ok", ok}};
    WebView::RunScript(m_browser, from_u8("window.geoSvar && window.geoSvar(" + msg.dump() + ")"));
}

}} // namespace Slic3r::GUI
