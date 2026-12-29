#include "GeoTools.hpp"

#include <cstring>
#include <vector>

#include <boost/beast/core/detail/base64.hpp>
#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>

#include <nlohmann/json.hpp>

#include <wx/sizer.h>

#include "libslic3r/GeoAxis.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/Utils.hpp"

#include "GeoBridge.hpp"
#include "GUI.hpp"
#include "GUI_App.hpp"
#include "I18N.hpp"
#include "MainFrame.hpp"
#include "MsgDialog.hpp"
#include "PartPlate.hpp"
#include "Plater.hpp"
#include "Tab.hpp"
#include "Widgets/WebView.hpp"

namespace Slic3r { namespace GUI {

// Largest STL the page may send, decoded.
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
    return safe.empty() ? "Vase" : safe;
}

GeoVaseDialog::GeoVaseDialog(wxWindow *parent)
    : wxDialog(parent, wxID_ANY, _L("Vase"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
{
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    m_browser   = WebView::CreateWebView(this, wxString::Format("file://%s/web/geo/index.html%s", from_u8(resources_dir()), wxGetApp().dark_mode() ? "?dark" : ""));
    if (m_browser == nullptr) {
        BOOST_LOG_TRIVIAL(error) << "GeoVaseDialog: could not create the web view";
    } else {
        sizer->Add(m_browser, 1, wxEXPAND);
        Bind(wxEVT_WEBVIEW_SCRIPT_MESSAGE_RECEIVED, &GeoVaseDialog::on_message, this, m_browser->GetId());
        Bind(wxEVT_WEBVIEW_NAVIGATING, &GeoVaseDialog::on_navigating, this, m_browser->GetId());
    }
    SetSizer(sizer);
    SetMinSize(wxSize(FromDIP(620), FromDIP(460)));
    SetSize(wxSize(FromDIP(820), FromDIP(600)));
    CentreOnParent();
    // Closing hides the window, so the vase is still there next time.
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent &evt) {
        if (evt.CanVeto()) {
            evt.Veto();
            Hide();
        } else
            evt.Skip();
    });
    wxGetApp().UpdateDlgDarkUI(this);
}

// The page is local and has no links out. Refuse anything else, since it can put files on the plate.
void GeoVaseDialog::on_navigating(wxWebViewEvent &evt)
{
    const wxString url = evt.GetURL().Lower();
    if (!url.StartsWith("file:") && !url.StartsWith("about:blank"))
        evt.Veto();
}

void GeoVaseDialog::on_message(wxWebViewEvent &evt)
{
    try {
        const nlohmann::json msg = nlohmann::json::parse(std::string(evt.GetString().ToUTF8().data()));
        if (msg.value("command", std::string()) != "geo_add")
            return;
        // Leave the web view's callback before touching the plate: loading may open dialogs.
        const std::string name  = msg.value("name", std::string("Vase"));
        const std::string stl   = msg.value("stl", std::string());
        const double      waves = msg.value("waves", 0.0);
        CallAfter([this, name, stl, waves]() { add_shape(name, stl, waves); });
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "GeoVaseDialog: bad message: " << e.what();
    }
}

void GeoVaseDialog::add_shape(const std::string &name, const std::string &stl_base64, double waves)
{
    namespace b64 = boost::beast::detail::base64;
    namespace fs  = boost::filesystem;

    if (wxGetApp().plater() == nullptr || stl_base64.empty() || stl_base64.size() / 4 * 3 > GEO_MAX_STL) {
        reply("The vase could not be sent.", false);
        return;
    }
    try {
        std::vector<char> data(b64::decoded_size(stl_base64.size()));
        data.resize(b64::decode(data.data(), stl_base64.data(), stl_base64.size()).first);
        // Binary STL: an 80 byte header, a count and 50 bytes for each triangle.
        if (data.size() < 134 || (data.size() - 84) % 50 != 0) {
            reply("The vase is not a valid STL.", false);
            return;
        }
        // The file name becomes the object's name.
        const fs::path dir = fs::temp_directory_path() / fs::unique_path("geo-slicer-%%%%-%%%%");
        fs::create_directories(dir);
        const fs::path file = dir / fs::path(from_u8(safe_name(name) + ".stl").ToStdWstring());
        {
            boost::nowide::ofstream out(file.string(), std::ios::binary);
            out.write(data.data(), std::streamsize(data.size()));
            if (!out.good()) {
                reply("The vase could not be saved.", false);
                return;
            }
        }
        if (wxGetApp().mainframe != nullptr)
            wxGetApp().mainframe->select_tab(size_t(MainFrame::tp3DEditor));
        const size_t              added = GeoBridge::load_model(file, true, waves);
        boost::system::error_code ec;
        fs::remove_all(dir, ec);
        if (added == 0) {
            reply("The vase did not reach the plate.", false);
            return;
        }
        reply("", true);
        Hide();
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "GeoVaseDialog: could not add shape: " << e.what();
        reply("Something went wrong. Try again.", false);
    }
}

void GeoVaseDialog::reply(const std::string &text, bool ok)
{
    if (m_browser == nullptr)
        return;
    const nlohmann::json msg = {{"text", text}, {"ok", ok}};
    WebView::RunScript(m_browser, from_u8("window.geoReply && window.geoReply(" + msg.dump() + ")"));
}

void geo_detect_axis(Tab *tab)
{
    Plater *plater = wxGetApp().plater();
    if (plater == nullptr || tab == nullptr)
        return;
    const auto show = [](const wxString &text, long style) { return MessageDialog(static_cast<wxWindow *>(wxGetApp().mainframe), text, _L("Axis"), style).ShowModal(); };

    PartPlate            *plate   = plater->get_partplate_list().get_curr_plate();
    const ModelObjectPtrs objects = plate != nullptr ? plate->get_objects_on_this_plate() : ModelObjectPtrs();
    if (objects.empty()) {
        show(_L("The plate is empty. Add a model first."), wxOK | wxICON_INFORMATION);
        return;
    }

    DynamicPrintConfig conf = wxGetApp().preset_bundle->prints.get_edited_preset().config;
    AxisSettings       settings;
    settings.mode      = AxisSettings::Auto;
    settings.bend      = conf.opt_float("axis_bend");
    settings.max_angle = conf.opt_float("axis_max_angle");

    wxString text;
    bool     useful = false;
    {
        wxBusyCursor busy;
        for (const ModelObject *object : objects) {
            if (object->instances.empty())
                continue;
            TriangleMesh mesh = object->raw_mesh();
            mesh.transform(object->instances.front()->get_transformation().get_matrix(), true);
            const auto field = AxisField::detect(mesh.its, settings);
            text += from_u8(object->name) + "\n";
            if (field->active()) {
                useful = true;
                text += wxString::Format(_L("Curved layers follow the top. %d%% of the top gets smooth. Bend %.1f mm, angle %.0f\u00b0."), int(std::lround(field->gain() * 100.)), field->bend(), field->angle());
            } else
                text += _(field->reason());
            text += "\n\n";
        }
    }
    if (!useful) {
        show(text.Trim(), wxOK | wxICON_INFORMATION);
        return;
    }
    if (objects.size() > 1) {
        show(text + _L("Curved layers work with one object on the plate, so move the others to their own plates."), wxOK | wxICON_INFORMATION);
        return;
    }
    if (conf.opt_enum<AxisMode>("axis_mode") == AxisMode::Auto) {
        show(text + _L("Auto detect is already on. Slice the plate to see the layers."), wxOK | wxICON_INFORMATION);
        return;
    }
    if (show(text + _L("Turn on Auto detect for this print?"), wxYES_NO | wxICON_QUESTION) == wxID_YES) {
        conf.set_key_value("axis_mode", new ConfigOptionEnum<AxisMode>(AxisMode::Auto));
        if (Tab *print = wxGetApp().get_tab(Preset::TYPE_PRINT))
            print->load_config(conf);
    }
}

}} // namespace Slic3r::GUI
