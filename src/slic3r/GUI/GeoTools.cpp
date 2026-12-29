#include "GeoTools.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#endif

#include <boost/algorithm/string.hpp>
#include <boost/beast/core/detail/base64.hpp>
#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>

#include <nlohmann/json.hpp>

#include <wx/display.h>
#include <wx/sizer.h>

#include "libslic3r/GeoAxis.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/Utils.hpp"

#include "libslic3r_version.h"
#include "slic3r/Utils/Http.hpp"

#include "GeoBridge.hpp"
#include "GUI.hpp"
#include "GUI_App.hpp"
#include "I18N.hpp"
#include "MainFrame.hpp"
#include "MsgDialog.hpp"
#include "PartPlate.hpp"
#include "Plater.hpp"
#include "Tab.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/WebView.hpp"
#include "Widgets/WebViewWatcher.hpp"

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
    : DPIDialog(parent, wxID_ANY, _L("Vase"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
{
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    m_browser   = WebView::CreateWebView(this, wxString::Format("file://%s/web/geo/index.html%s", from_u8(resources_dir()), wxGetApp().dark_mode() ? "?dark" : ""));
    const auto fault = WebView::CreationFault(m_browser);
    if (m_browser == nullptr || fault == WebViewWatcher::Fault::BackendUnavailable || fault == WebViewWatcher::Fault::ResourceMissing) {
        BOOST_LOG_TRIVIAL(error) << "GeoVaseDialog: could not create the web view";
        if (m_browser != nullptr)
            m_browser->Hide();
        SetBackgroundColour(*wxWHITE);
        sizer->AddStretchSpacer();
        sizer->Add(new Label(this, Label::Body_14, _L("The vase menu could not be opened. Restart the program and try again.")), 0, wxALIGN_CENTER | wxALL, FromDIP(20));
        sizer->AddStretchSpacer();
    } else {
        sizer->Add(m_browser, 1, wxEXPAND);
        Bind(wxEVT_WEBVIEW_SCRIPT_MESSAGE_RECEIVED, &GeoVaseDialog::on_message, this, m_browser->GetId());
        Bind(wxEVT_WEBVIEW_NAVIGATING, &GeoVaseDialog::on_navigating, this, m_browser->GetId());
    }
    SetSizer(sizer);
    set_min_size();
    const wxSize room = wxDisplay(parent).GetClientArea().GetSize();
    SetSize(wxSize(std::min(FromDIP(840), room.x), std::min(FromDIP(620), room.y)));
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

void GeoVaseDialog::Popup()
{
    if (IsIconized())
        Iconize(false);
    Show();
    Raise();
    // The page handles Enter and Esc, so it needs the keyboard.
    if (m_browser != nullptr)
        m_browser->SetFocus();
}

void GeoVaseDialog::set_min_size()
{
    const wxSize room = wxDisplay(this).GetClientArea().GetSize();
    SetMinSize(wxSize(std::min(FromDIP(640), room.x), std::min(FromDIP(460), room.y)));
}

void GeoVaseDialog::on_dpi_changed(const wxRect &) { set_min_size(); }

// The page is local and has no links out. Refuse anything else, since it can put files on the plate.
void GeoVaseDialog::on_navigating(wxWebViewEvent &evt)
{
    const wxString url = evt.GetURL().Lower();
    if (!(url.StartsWith("file:") && url.BeforeFirst('?').EndsWith("/web/geo/index.html")) && !url.StartsWith("about:blank"))
        evt.Veto();
}

void GeoVaseDialog::on_message(wxWebViewEvent &evt)
{
    try {
        const nlohmann::json msg = nlohmann::json::parse(std::string(evt.GetString().ToUTF8().data()));
        const std::string command = msg.value("command", std::string());
        if (command == "geo_close") {
            CallAfter([this]() { Hide(); });
            return;
        }
        if (command != "geo_add")
            return;
        // Leave the web view's callback before touching the plate: loading may open dialogs.
        const std::string name  = msg.value("name", std::string("Vase"));
        const std::string stl   = msg.value("stl", std::string());
        const double      waves = msg.value("waves", 0.0);
        CallAfter([this, name, stl, waves]() { add_shape(name, stl, waves); });
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "GeoVaseDialog: bad message: " << e.what();
        reply("The vase could not be sent.", false);
    }
}

void GeoVaseDialog::add_shape(const std::string &name, const std::string &stl_base64, double waves)
{
    namespace b64 = boost::beast::detail::base64;
    namespace fs  = boost::filesystem;

    // The window stays open during slicing, while the icon in the toolbar is off.
    if (wxGetApp().plater() != nullptr && !wxGetApp().plater()->can_add_model()) {
        reply("The plate is being sliced. Try again when it is done.", false);
        return;
    }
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
        boost::system::error_code ec;
        // Spiral vase is a setting for the whole print, so ask before it changes the other models.
        if (!wxGetApp().plater()->model().objects.empty() &&
            MessageDialog(this, _L("A vase prints with one wall and no infill, and these settings also change the other models. Add the vase?"), _L("Vase"), wxYES_NO | wxICON_QUESTION).ShowModal() != wxID_YES) {
            fs::remove_all(dir, ec);
            reply("", true);
            return;
        }
        const size_t added = GeoBridge::load_model(file, true, waves);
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

static const char *const MAKERWORLD_URL = "https://makerworld.com/en";

GeoMakerWorld::GeoMakerWorld(wxWindow *parent) : wxPanel(parent, wxID_ANY)
{
    SetBackgroundColour(*wxWHITE);
    SetSizer(new wxBoxSizer(wxVERTICAL));
}

// The website is first loaded when the tab is opened.
bool GeoMakerWorld::Show(bool show)
{
    const bool changed = wxPanel::Show(show);
    if (show && m_browser == nullptr)
        CallAfter([this]() { open(); });
    return changed;
}

void GeoMakerWorld::open()
{
    if (m_browser != nullptr)
        return;
    auto *bar = new wxBoxSizer(wxHORIZONTAL);
    auto  add = [this, bar](const wxString &label, std::function<void()> action) {
        auto *button = new Button(this, label);
        button->SetMinSize(wxSize(-1, FromDIP(26)));
        button->SetCornerRadius(FromDIP(13));
        button->Bind(wxEVT_BUTTON, [action](wxCommandEvent &) { action(); });
        bar->Add(button, 0, wxLEFT, FromDIP(8));
    };
    add(_L("Back"), [this]() { if (m_browser->CanGoBack()) m_browser->GoBack(); });
    add(_L("Reload"), [this]() { m_browser->Reload(); });
    add(_L("Home page"), [this]() { m_browser->LoadURL(MAKERWORLD_URL); });
    add(_L("Open in browser"), [this]() { wxLaunchDefaultBrowser(m_browser->GetCurrentURL().StartsWith("https://") ? m_browser->GetCurrentURL() : wxString(MAKERWORLD_URL)); });
    GetSizer()->Add(bar, 0, wxTOP | wxBOTTOM, FromDIP(6));

    m_browser = WebView::CreateWebView(this, "about:blank", "GeoMakerWorld");
    // Say who we are: a normal browser page in Geo Slicer, not Bambu Studio.
    m_browser->SetUserAgent(wxString::Format("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/107.0.0.0 Safari/537.36 Edg/107.0.1418.52 GeoSlicer/%s (%s)",
                                             SLIC3R_VERSION, wxGetApp().dark_mode() ? "dark" : "light"));
    GetSizer()->Add(m_browser, 1, wxEXPAND);
    Bind(wxEVT_WEBVIEW_NAVIGATING, &GeoMakerWorld::on_navigating, this, m_browser->GetId());
    Bind(wxEVT_WEBVIEW_NEWWINDOW, &GeoMakerWorld::on_new_window, this, m_browser->GetId());
    m_browser->LoadURL(MAKERWORLD_URL);
    wxGetApp().UpdateDarkUIWin(this);
    Layout();
}

void GeoMakerWorld::on_navigating(wxWebViewEvent &evt)
{
    const std::string url   = into_u8(evt.GetURL());
    const std::string lower = boost::to_lower_copy(url);
    if (boost::starts_with(lower, "bambustudio:") || boost::starts_with(lower, "bambustudioopen:")) {
        evt.Veto();
        CallAfter([url]() { wxGetApp().open_model_link(url); });
    } else if (!boost::starts_with(lower, "https:") && !boost::starts_with(lower, "about:") && !boost::starts_with(lower, "blob:") && !boost::starts_with(lower, "data:"))
        evt.Veto();
}

void GeoMakerWorld::on_new_window(wxWebViewEvent &evt)
{
    const std::string url = into_u8(evt.GetURL());
    if (boost::istarts_with(url, "bambustudio"))
        CallAfter([url]() { wxGetApp().open_model_link(url); });
    else if (boost::istarts_with(url, "https://"))
        m_browser->LoadURL(evt.GetURL());
}

// Is a program registered for bambu-connect:// links?
static bool bambu_connect_installed()
{
#ifdef _WIN32
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, L"bambu-connect\\shell\\open\\command", 0, KEY_READ, &key) != ERROR_SUCCESS)
        return false;
    RegCloseKey(key);
#endif
    return true;
}

void geo_send_to_bambu_connect()
{
    namespace fs = boost::filesystem;
    static const char *const PAGE = "https://wiki.bambulab.com/en/software/bambu-connect";

    Plater    *plater = wxGetApp().plater();
    MainFrame *frame  = wxGetApp().mainframe;
    if (plater == nullptr)
        return;
    const auto show = [frame](const wxString &text, long style) { return MessageDialog(static_cast<wxWindow *>(frame), text, _L("Bambu Connect"), style).ShowModal(); };
    if (!bambu_connect_installed()) {
        if (show(_L("Bambu Connect is not installed. It is a free program from Bambu Lab that sends prints from other slicers to your printer. Open its page?"), wxYES_NO | wxICON_INFORMATION) == wxID_YES)
            wxLaunchDefaultBrowser(PAGE);
        return;
    }
    PartPlate *plate = plater->get_partplate_list().get_curr_plate();
    if (plater->is_background_process_slicing() || plate == nullptr || !plate->is_slice_result_ready_for_export()) {
        show(_L("Slice the plate first."), wxOK | wxICON_INFORMATION);
        return;
    }
    try {
        // Bambu Connect reads the file after this returns, so files from earlier prints are removed first, and this one stays.
        const fs::path            dir = fs::path(from_u8(data_dir()).ToStdWstring()) / "bambu-connect";
        boost::system::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
        std::string name = "Geo Slicer print";
        if (const ModelObjectPtrs objects = plate->get_objects_on_this_plate(); !objects.empty())
            name = safe_name(fs::path(from_u8(objects.front()->name).ToStdWstring()).stem().string());
        const fs::path file = dir / fs::path(from_u8(name + ".gcode.3mf").ToStdWstring());
        if (plater->export_3mf(file, SaveStrategy::Silence | SaveStrategy::SplitModel | SaveStrategy::WithGcode | SaveStrategy::SkipModel,
                               plater->get_partplate_list().get_curr_plate_index()) < 0) {
            show(_L("The print could not be saved."), wxOK | wxICON_ERROR);
            return;
        }
        const std::string path = into_u8(wxString(file.wstring()));
        wxLaunchDefaultBrowser(from_u8("bambu-connect://import-file?path=" + Http::url_encode(path) + "&name=" + Http::url_encode(name) + "&version=1.0.0"));
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "Bambu Connect: " << e.what();
        show(_L("The print could not be sent to Bambu Connect."), wxOK | wxICON_ERROR);
    }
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
