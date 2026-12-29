#include "GeoTools.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <ctime>
#include <sstream>
#include <thread>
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
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/sizer.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>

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
#include "Widgets/ProgressDialog.hpp"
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

struct GeoSite { const char *name; const char *url; };
static const GeoSite GEO_SITES[] = {
    {"MakerWorld", "https://makerworld.com/en"},
    {"Printables", "https://www.printables.com/model"},
    {"Thingiverse", "https://www.thingiverse.com"},
};

GeoModels::GeoModels(wxWindow *parent) : wxPanel(parent, wxID_ANY)
{
    SetBackgroundColour(*wxWHITE);
    SetSizer(new wxBoxSizer(wxVERTICAL));
    m_timer.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent &) { watch_downloads(); });
}

// The website is first loaded when the tab is opened.
bool GeoModels::Show(bool show)
{
    const bool changed = wxPanel::Show(show);
    if (show && m_browser == nullptr)
        CallAfter([this]() { open(); });
    return changed;
}

void GeoModels::open()
{
    if (m_browser != nullptr)
        return;
    auto *bar = new wxBoxSizer(wxHORIZONTAL);
    auto  add = [this, bar](const wxString &label, std::function<void()> action) {
        auto *button = new Button(this, label);
        button->SetFont(Label::Body_13);
        button->SetMinSize(wxSize(-1, FromDIP(26)));
        button->SetCornerRadius(FromDIP(13));
        button->Bind(wxEVT_BUTTON, [action](wxCommandEvent &) { action(); });
        bar->Add(button, 0, wxLEFT, FromDIP(8));
    };
    for (const GeoSite &site : GEO_SITES)
        add(site.name, [this, &site]() { m_browser->LoadURL(site.url); });
    bar->AddStretchSpacer();
    add(_L("Back"), [this]() { if (m_browser->CanGoBack()) m_browser->GoBack(); });
    add(_L("Reload"), [this]() { m_browser->Reload(); });
    add(_L("Open in browser"), [this]() { wxLaunchDefaultBrowser(m_browser->GetCurrentURL().StartsWith("https://") ? m_browser->GetCurrentURL() : wxString(GEO_SITES[0].url)); });
    bar->AddSpacer(FromDIP(8));
    GetSizer()->Add(bar, 0, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(6));

    m_browser = WebView::CreateWebView(this, "about:blank", "GeoModels");
    // Say who we are: a normal browser page in Geo Slicer, not Bambu Studio.
    m_browser->SetUserAgent(wxString::Format("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/107.0.0.0 Safari/537.36 Edg/107.0.1418.52 GeoSlicer/%s (%s)",
                                             SLIC3R_VERSION, wxGetApp().dark_mode() ? "dark" : "light"));
    GetSizer()->Add(m_browser, 1, wxEXPAND);
    Bind(wxEVT_WEBVIEW_NAVIGATING, &GeoModels::on_navigating, this, m_browser->GetId());
    Bind(wxEVT_WEBVIEW_NEWWINDOW, &GeoModels::on_new_window, this, m_browser->GetId());
    m_browser->LoadURL(GEO_SITES[0].url);
    wxGetApp().UpdateDarkUIWin(this);
    Layout();
    m_since = std::time(nullptr);
    m_timer.Start(1500);
}

// "Open in slicer" links are made for several programs, and they all look alike: name://open?file=address
static bool is_model_link(const std::string &url)
{
    const std::string lower = boost::to_lower_copy(url);
    for (const char *name : {"bambustudio:", "bambustudioopen:", "prusaslicer:", "orcaslicer:", "cura:", "geoslicer:"})
        if (boost::starts_with(lower, name))
            return true;
    return false;
}

void GeoModels::on_navigating(wxWebViewEvent &evt)
{
    const std::string url   = into_u8(evt.GetURL());
    const std::string lower = boost::to_lower_copy(url);
    if (is_model_link(url)) {
        evt.Veto();
        CallAfter([this, url]() { open_link(url); });
    } else if (!boost::starts_with(lower, "https:") && !boost::starts_with(lower, "about:") && !boost::starts_with(lower, "blob:") && !boost::starts_with(lower, "data:"))
        evt.Veto();
}

void GeoModels::on_new_window(wxWebViewEvent &evt)
{
    const std::string url = into_u8(evt.GetURL());
    if (is_model_link(url))
        CallAfter([this, url]() { open_link(url); });
    else if (boost::istarts_with(url, "https://"))
        m_browser->LoadURL(evt.GetURL());
}

static bool is_model_file(const boost::filesystem::path &file)
{
    const std::string ext = boost::to_lower_copy(file.extension().string());
    return ext == ".3mf" || ext == ".stl" || ext == ".step" || ext == ".stp" || ext == ".obj";
}

static boost::filesystem::path downloads_dir() { return boost::filesystem::path(wxStandardPaths::Get().GetUserDir(wxStandardPaths::Dir_Downloads).ToStdWstring()); }

// Downloads the model that a link points at, and puts it on the plate.
void GeoModels::open_link(const std::string &link)
{
    namespace fs = boost::filesystem;
    const auto fail = [](const wxString &why) { MessageDialog(static_cast<wxWindow *>(wxGetApp().mainframe), why, _L("Models"), wxOK | wxICON_WARNING).ShowModal(); };

    std::string  url = Http::url_decode(link);
    const size_t pos = url.find("https://", url.find(':') + 1);
    if (pos == std::string::npos) {
        fail(_L("This link has no model in it."));
        return;
    }
    url = url.substr(pos);
    std::string  name;
    const size_t named = url.find("&name=");
    if (named != std::string::npos) {
        name = url.substr(named + 6);
        url.erase(named);
    } else
        name = url.substr(0, url.find('?')).substr(url.substr(0, url.find('?')).rfind('/') + 1);
    name = fs::path(from_u8(name).ToStdWstring()).filename().string();
    if (!is_model_file(name)) {
        fail(_L("This file is not a model that can be opened here. Download it on the page instead."));
        return;
    }

    // The slicer's own download needs Bambu Lab's network plugin, so this one stands alone.
    std::string       data;
    std::atomic<int>  percent { 0 }, state { 0 }; // state: 0 running, 1 done, 2 failed
    std::atomic<bool> stop { false };
    std::thread       worker([&]() {
        Http::get(url).size_limit(500 * 1024 * 1024)
            .on_progress([&](Http::Progress p, bool &cancel) { if (p.dltotal > 0) percent = int(p.dlnow * 100 / p.dltotal); cancel = stop; })
            .on_error([&](std::string, std::string, unsigned) { state = 2; })
            .on_complete([&](std::string body, unsigned) { data = std::move(body); state = data.empty() ? 2 : 1; })
            .perform_sync();
        if (state == 0)
            state = 2;
    });
    {
        ProgressDialog dialog(_L("Models"), from_u8(name), 100, wxGetApp().mainframe, wxPD_AUTO_HIDE | wxPD_APP_MODAL | wxPD_CAN_ABORT);
        while (state == 0) {
            if (!dialog.Update(std::min(99, percent.load())))
                stop = true;
            wxMilliSleep(60);
        }
    }
    worker.join();
    if (stop)
        return;
    if (state != 1) {
        fail(_L("The model could not be downloaded. Download it on the page instead."));
        return;
    }
    fs::path                  file = downloads_dir() / fs::path(from_u8(name).ToStdWstring());
    boost::system::error_code ec;
    for (int i = 2; fs::exists(file, ec); ++i)
        file = downloads_dir() / fs::path(from_u8(fs::path(name).stem().string() + " (" + std::to_string(i) + ")" + fs::path(name).extension().string()).ToStdWstring());
    {
        boost::nowide::ofstream out(into_u8(wxString(file.wstring())), std::ios::binary);
        out.write(data.data(), std::streamsize(data.size()));
        if (!out.good()) {
            fail(_L("The model could not be saved."));
            return;
        }
    }
    m_known.insert(file.wstring());
    put_on_plate(file);
}

void GeoModels::put_on_plate(const boost::filesystem::path &file)
{
    wxGetApp().mainframe->select_tab(size_t(MainFrame::tp3DEditor));
    if (GeoBridge::load_model(file, false) == 0)
        MessageDialog(static_cast<wxWindow *>(wxGetApp().mainframe), _L("The model could not be opened."), _L("Models"), wxOK | wxICON_WARNING).ShowModal();
}

// The download button on a page saves the file in Downloads. Offer to put it on the plate.
void GeoModels::watch_downloads()
{
    namespace fs = boost::filesystem;
    if (!IsShownOnScreen() || m_asking)
        return;
    boost::system::error_code ec;
    for (fs::directory_iterator it(downloads_dir(), ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path file = it->path();
        if (!is_model_file(file) || m_known.count(file.wstring()) != 0 || !fs::is_regular_file(file, ec))
            continue;
        const std::time_t when = fs::last_write_time(file, ec);
        const auto        size = fs::file_size(file, ec);
        if (ec || when < m_since) {
            ec.clear();
            m_known.insert(file.wstring());
            continue;
        }
        // Wait until the file has stopped growing.
        if (m_growing != std::make_pair(file.wstring(), size) || size == 0) {
            m_growing = std::make_pair(file.wstring(), size);
            return;
        }
        m_known.insert(file.wstring());
        m_asking = true;
        const bool yes = MessageDialog(static_cast<wxWindow *>(wxGetApp().mainframe), wxString::Format(_L("Put %s on the plate?"), wxString(file.filename().wstring())), _L("Models"), wxYES_NO | wxICON_QUESTION).ShowModal() == wxID_YES;
        m_asking = false;
        if (yes)
            put_on_plate(file);
        return;
    }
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

// Saves the sliced plate as a finished print for another program. Empty if that failed, after telling the user why.
static boost::filesystem::path save_finished_plate(const wxString &title, std::string &name)
{
    namespace fs = boost::filesystem;
    Plater    *plater = wxGetApp().plater();
    const auto show   = [&title](const wxString &text, long style) { MessageDialog(static_cast<wxWindow *>(wxGetApp().mainframe), text, title, style).ShowModal(); };
    PartPlate *plate  = plater->get_partplate_list().get_curr_plate();
    if (plater->is_background_process_slicing() || plate == nullptr || !plate->is_slice_result_ready_for_export()) {
        show(_L("Slice the plate first."), wxOK | wxICON_INFORMATION);
        return {};
    }
    try {
        // The other program reads the file after this returns, so only old files are removed.
        const fs::path            dir = fs::path(from_u8(data_dir()).ToStdWstring()) / "finished";
        boost::system::error_code ec;
        fs::create_directories(dir);
        std::vector<fs::path> old;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            if (std::difftime(std::time(nullptr), fs::last_write_time(it->path(), ec)) > 24 * 3600)
                old.push_back(it->path());
        for (const fs::path &file : old)
            fs::remove(file, ec);
        name = "Geo Slicer print";
        if (const ModelObjectPtrs objects = plate->get_objects_on_this_plate(); !objects.empty())
            name = safe_name(into_u8(wxString(fs::path(from_u8(objects.front()->name).ToStdWstring()).stem().wstring())));
        const std::string stamp = into_u8(wxDateTime::Now().Format(" %H%M%S"));
        const fs::path    file  = dir / fs::path(from_u8(name + stamp + ".gcode.3mf").ToStdWstring());
        if (plater->export_3mf(file, SaveStrategy::Silence | SaveStrategy::SplitModel | SaveStrategy::WithGcode | SaveStrategy::SkipModel,
                               plater->get_partplate_list().get_curr_plate_index()) >= 0 && fs::exists(file, ec))
            return file;
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "Could not save the finished plate: " << e.what();
    }
    show(_L("The print could not be saved."), wxOK | wxICON_ERROR);
    return {};
}

// The real Bambu Studio on this computer, or an empty path.
static boost::filesystem::path find_bambu_studio()
{
    namespace fs = boost::filesystem;
    boost::system::error_code ec;
#ifdef _WIN32
    for (const HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER})
        for (const REGSAM view : {KEY_WOW64_64KEY, KEY_WOW64_32KEY}) {
            wchar_t value[MAX_PATH * 2] = {};
            DWORD   bytes = sizeof(value) - sizeof(wchar_t);
            HKEY    key   = nullptr;
            if (RegOpenKeyExW(root, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\bambu-studio.exe", 0, KEY_READ | view, &key) != ERROR_SUCCESS)
                continue;
            const LONG got = RegQueryValueExW(key, nullptr, nullptr, nullptr, reinterpret_cast<LPBYTE>(value), &bytes);
            RegCloseKey(key);
            std::wstring text(value);
            text.erase(std::remove(text.begin(), text.end(), L'"'), text.end());
            if (got == ERROR_SUCCESS && !text.empty() && fs::is_regular_file(fs::path(text), ec))
                return fs::path(text);
        }
    for (const char *name : {"ProgramFiles", "ProgramW6432", "ProgramFiles(x86)", "LOCALAPPDATA"}) {
        wxString dir;
        if (!wxGetEnv(name, &dir))
            continue;
        for (const wchar_t *sub : {L"Bambu Studio", L"Programs\\Bambu Studio"})
            if (const fs::path file = fs::path(dir.ToStdWstring()) / sub / "bambu-studio.exe"; fs::is_regular_file(file, ec))
                return file;
    }
#endif
    return {};
}

void geo_open_in_bambu_studio()
{
    const wxString title = _L("Bambu Studio");
    if (wxGetApp().plater() == nullptr)
        return;
    const boost::filesystem::path program = find_bambu_studio();
    if (program.empty()) {
        if (MessageDialog(static_cast<wxWindow *>(wxGetApp().mainframe), _L("Bambu Studio was not found on this computer. Open Bambu Lab's download page?"), title, wxYES_NO | wxICON_INFORMATION).ShowModal() == wxID_YES)
            wxLaunchDefaultBrowser("https://bambulab.com/en/download/studio");
        return;
    }
    std::string                   name;
    const boost::filesystem::path file = save_finished_plate(title, name);
    if (file.empty())
        return;
    if (wxExecute("\"" + wxString(program.wstring()) + "\" \"" + wxString(file.wstring()) + "\"", wxEXEC_ASYNC) == 0)
        MessageDialog(static_cast<wxWindow *>(wxGetApp().mainframe), _L("Bambu Studio could not be started."), title, wxOK | wxICON_ERROR).ShowModal();
}

void geo_send_to_bambu_connect()
{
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
    std::string                   name;
    const boost::filesystem::path file = save_finished_plate(_L("Bambu Connect"), name);
    if (!file.empty())
        wxLaunchDefaultBrowser(from_u8("bambu-connect://import-file?path=" + Http::url_encode(into_u8(wxString(file.wstring()))) + "&name=" + Http::url_encode(name) + "&version=1.0.0"));
}

static AxisSettings axis_settings(const DynamicPrintConfig &conf)
{
    AxisSettings out;
    out.mode      = AxisSettings::Mode(int(conf.opt_enum<AxisMode>("axis_mode")));
    out.bend      = conf.opt_float("axis_bend");
    out.max_angle = conf.opt_float("axis_max_angle");
    out.direction = conf.opt_float("axis_direction");
    out.start     = conf.opt_float("axis_start");
    out.end       = conf.opt_float("axis_end");
    out.waves     = conf.opt_int("axis_waves");
    out.thickness = conf.option<ConfigOptionPercent>("axis_thickness")->value / 100.;
    out.step      = conf.opt_float("axis_step");
    return out;
}

GeoAxisPreview::GeoAxisPreview(wxWindow *parent) : wxWindow(parent, wxID_ANY)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetMinSize(wxSize(FromDIP(200), FromDIP(150)));
    Bind(wxEVT_PAINT, [this](wxPaintEvent &) { paint(); });
    Bind(wxEVT_SIZE, [this](wxSizeEvent &evt) { Refresh(); evt.Skip(); });
    Bind(wxEVT_TIMER, [this](wxTimerEvent &) { if (IsShownOnScreen()) check(); });
    m_timer.SetOwner(this);
    m_timer.Start(400);
}

// Makes a new picture when the settings or the model have changed.
void GeoAxisPreview::check()
{
    Plater    *plater = wxGetApp().plater();
    PartPlate *plate  = plater != nullptr ? plater->get_partplate_list().get_curr_plate() : nullptr;
    if (plate == nullptr)
        return;
    const DynamicPrintConfig &conf     = wxGetApp().preset_bundle->prints.get_edited_preset().config;
    AxisSettings              settings = axis_settings(conf);
    const ModelObjectPtrs     objects  = plate->get_objects_on_this_plate();
    const ModelObject        *object   = objects.empty() || objects.front()->instances.empty() ? nullptr : objects.front();

    std::ostringstream seen;
    seen << settings.mode << ' ' << settings.bend << ' ' << settings.max_angle << ' ' << settings.direction << ' ' << settings.start << ' ' << settings.end << ' ' << settings.waves << ' '
         << settings.thickness << ' ' << objects.size() << ' ' << conf.opt_float("layer_height");
    if (object != nullptr) {
        seen << ' ' << object->id().id;
        const Transform3d t = object->instances.front()->get_transformation().get_matrix();
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 4; ++j)
                if (j < 3 || i == 2)
                    seen << ' ' << t(i, j);
        for (const ModelVolume *volume : object->volumes)
            seen << ' ' << volume->id().id << ' ' << volume->get_matrix().matrix().sum() << ' ' << volume->mesh().facets_count();
    }
    if (seen.str() == m_seen)
        return;
    m_seen = seen.str();
    m_lines.clear();
    m_width = m_height = 0.;

    indexed_triangle_set its;
    if (object != nullptr) {
        TriangleMesh mesh = object->raw_mesh();
        mesh.transform(object->instances.front()->get_transformation().get_matrix(), true);
        its = std::move(mesh.its);
    }
    if (its.indices.empty())
        m_text = _L("Add a model to see its layers here.");
    else if (its.indices.size() > 1500000)
        m_text = _L("This model has too many details for the live picture.");
    else {
        // To the middle of the model, with the bottom at 0, and turned so that the cut runs along X.
        Vec3f lo = its.vertices.front(), hi = lo;
        for (const Vec3f &v : its.vertices) { lo = lo.cwiseMin(v); hi = hi.cwiseMax(v); }
        const Vec3f mid((lo.x() + hi.x()) / 2.f, (lo.y() + hi.y()) / 2.f, lo.z());
        for (Vec3f &v : its.vertices)
            v -= mid;
        const auto   field = AxisField::detect(its, settings);
        const bool   turned = settings.mode == AxisSettings::Waves || settings.mode == AxisSettings::Tilt;
        const double a = turned ? settings.direction * PI / 180. : 0., ca = std::cos(a), sa = std::sin(a);
        const double half = (std::abs(ca) * (hi.x() - lo.x()) + std::abs(sa) * (hi.y() - lo.y())) / 2.;
        m_width  = 2. * half;
        m_height = hi.z() - lo.z();

        // Where the cut goes into and out of the model, for each column of the picture.
        static constexpr int COLUMNS = 320;
        std::vector<std::vector<double>> cuts(COLUMNS + 1);
        const auto                       column = [&](int i) { return -half + m_width * (i + 0.013) / COLUMNS; };
        for (const Vec3i32 &face : its.indices) {
            double u[3], v[3], z[3];
            for (int k = 0; k < 3; ++k) {
                const Vec3f &p = its.vertices[face[k]];
                u[k] = p.x() * ca + p.y() * sa; v[k] = -p.x() * sa + p.y() * ca + 0.0017; z[k] = p.z();
            }
            double pu[2], pz[2]; int n = 0;
            for (int k = 0; k < 3 && n < 2; ++k) {
                const int j = (k + 1) % 3;
                if ((v[k] > 0.) != (v[j] > 0.)) {
                    const double t = v[k] / (v[k] - v[j]);
                    pu[n] = u[k] + t * (u[j] - u[k]); pz[n++] = z[k] + t * (z[j] - z[k]);
                }
            }
            if (n < 2 || pu[0] == pu[1])
                continue;
            if (pu[0] > pu[1]) { std::swap(pu[0], pu[1]); std::swap(pz[0], pz[1]); }
            const int from = std::max(0, int(std::ceil((pu[0] + half) / m_width * COLUMNS - 0.013))), to = std::min(COLUMNS, int(std::floor((pu[1] + half) / m_width * COLUMNS - 0.013)));
            for (int i = from; i <= to; ++i)
                cuts[i].push_back(pz[0] + (column(i) - pu[0]) / (pu[1] - pu[0]) * (pz[1] - pz[0]));
        }
        for (auto &cut : cuts)
            std::sort(cut.begin(), cut.end());
        const auto inside = [&cuts](int i, double z) { return (std::lower_bound(cuts[i].begin(), cuts[i].end(), z) - cuts[i].begin()) % 2 == 1; };

        // Not every layer fits in the picture, so show about 30 of them.
        const double every = std::max(conf.opt_float("layer_height"), m_height / 30.);
        const double extra = field->bend();
        for (double L = every / 2.; L < m_height + extra; L += every) {
            Line line;
            for (int i = 0; i <= COLUMNS; ++i) {
                const double z = field->z(column(i) * ca, column(i) * sa, L);
                if (inside(i, z))
                    line.points.emplace_back(column(i) + half, z);
                if ((!inside(i, z) || i == COLUMNS) && !line.points.empty()) {
                    m_lines.push_back(std::move(line));
                    line = Line();
                }
            }
        }
        if (objects.size() > 1 && settings.mode != AxisSettings::Off)
            m_text = _L("Curved layers need the plate to themselves. This shows the first model.");
        else if (field->active())
            m_text = wxString::Format(_L("Bend %.2f mm, steepest %.1f\u00b0"), field->bend(), field->angle());
        else
            m_text = settings.mode == AxisSettings::Off ? _L("Flat layers") : _(field->reason());
    }
    Refresh();
}

void GeoAxisPreview::paint()
{
    wxAutoBufferedPaintDC dc(this);
    const bool     dark = wxGetApp().dark_mode();
    const wxSize   size = GetClientSize();
    dc.SetBackground(wxBrush(dark ? wxColour(45, 45, 49) : *wxWHITE));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
    if (!gc)
        return;
    const double pad = FromDIP(8), text = FromDIP(22);
    gc->SetBrush(wxBrush(dark ? wxColour(56, 56, 62) : wxColour(244, 244, 244)));
    gc->SetPen(*wxTRANSPARENT_PEN);
    gc->DrawRoundedRectangle(0, 0, size.x, size.y, FromDIP(8));
    if (m_width > 0. && m_height > 0.) {
        const double room_x = size.x - 2 * pad, room_y = size.y - 2 * pad - text;
        const double scale = std::min(room_x / m_width, room_y / m_height), x0 = (size.x - m_width * scale) / 2., y0 = pad + (room_y + m_height * scale) / 2.;
        gc->SetPen(wxPen(wxColour(0, 174, 66), std::max(1, FromDIP(1))));
        for (const Line &line : m_lines) {
            wxGraphicsPath path = gc->CreatePath();
            path.MoveToPoint(x0 + line.points.front().m_x * scale, y0 - line.points.front().m_y * scale);
            for (const wxPoint2DDouble &p : line.points)
                path.AddLineToPoint(x0 + p.m_x * scale, y0 - p.m_y * scale);
            gc->StrokePath(path);
        }
    }
    gc->SetFont(Label::Body_12, dark ? wxColour(239, 239, 240) : wxColour(38, 46, 48));
    double w = 0., h = 0.;
    wxString shown = m_text;
    gc->GetTextExtent(shown, &w, &h);
    while (w > size.x - 2 * pad && shown.length() > 4) {
        shown = shown.Left(shown.length() - 4) + "...";
        gc->GetTextExtent(shown, &w, &h);
    }
    gc->DrawText(shown, (size.x - w) / 2., size.y - pad / 2. - h);
    SetToolTip(m_text);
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

    DynamicPrintConfig conf     = wxGetApp().preset_bundle->prints.get_edited_preset().config;
    AxisSettings       settings = axis_settings(conf);
    settings.mode = AxisSettings::Auto;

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
