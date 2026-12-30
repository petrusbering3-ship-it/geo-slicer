#include "GeoPrints.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#include <shellapi.h>
#endif

#include <boost/beast/core/detail/base64.hpp>
#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>

#include <wx/datetime.h>
#include <wx/image.h>
#include <wx/mstream.h>
#include <wx/sizer.h>
#include <wx/utils.h>

#include "libslic3r/AppConfig.hpp"
#include "libslic3r/GeoAxis.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/Utils.hpp"
#include "libslic3r/miniz_extension.hpp"

#include "slic3r/Utils/Http.hpp"

#include "GLToolbar.hpp"
#include "GUI.hpp"
#include "GUI_App.hpp"
#include "I18N.hpp"
#include "MainFrame.hpp"
#include "MsgDialog.hpp"
#include "NotificationManager.hpp"
#include "PartPlate.hpp"
#include "Plater.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/WebView.hpp"

namespace fs = boost::filesystem;
using nlohmann::json;

namespace Slic3r { namespace GUI {

// Older prints are removed from the list and the disk. Prints in the queue stay.
static constexpr size_t MAX_PRINTS = 100;

static fs::path    to_path(const std::string &utf8) { return fs::path(from_u8(utf8).ToStdWstring()); }
static std::string to_text(const fs::path &path) { return into_u8(wxString(path.wstring())); }

static int show(const wxString &text, long style, const wxString &title = _L("Print"))
{
    return MessageDialog(static_cast<wxWindow *>(wxGetApp().mainframe), text, title, style).ShowModal();
}

// Ids and file names come back from a file that anyone can edit, and they lead to files that get removed.
static bool is_plain(const std::string &name)
{
    return !name.empty() && name != "." && name != ".." && name.find_first_of("/\\:") == std::string::npos;
}

static std::string file_name(const std::string &name)
{
    std::string safe;
    for (const unsigned char c : name) {
        if (c < 32 || std::strchr("<>:\"/\\|?*.", c) != nullptr)
            continue;
        if (safe.size() >= 60 && (c & 0xC0) != 0x80)
            break;
        safe += char(c);
    }
    return safe.empty() ? "Geo Slicer print" : safe;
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

// wxWidgets writes the link in a different way (import-file/?path=), so Windows gets it exactly as Bambu Lab describes it.
static bool open_link(const wxString &link)
{
#ifdef _WIN32
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", link.wc_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
#else
    return wxLaunchDefaultBrowser(link);
#endif
}

// The real Bambu Studio on this computer, or an empty path.
static fs::path find_bambu_studio()
{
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

// The program that Auto stands for. Auto again if there is none.
static GeoTarget installed_program()
{
    const bool studio = !find_bambu_studio().empty();
    if (studio && wxGetApp().app_config->get("geo_print_with") == "studio")
        return GeoTarget::Studio;
    return bambu_connect_installed() ? GeoTarget::Connect : studio ? GeoTarget::Studio : GeoTarget::Auto;
}

static wxString program_name(GeoTarget target) { return target == GeoTarget::Studio ? "Bambu Studio" : "Bambu Connect"; }

// Finds the program before any work is done, and offers its page if it is missing.
static bool find_program(GeoTarget &target)
{
    const bool any = target == GeoTarget::Auto;
    if (any)
        target = installed_program();
    if (target == GeoTarget::Queue || (target == GeoTarget::Connect && bambu_connect_installed()) || (target == GeoTarget::Studio && !find_bambu_studio().empty()))
        return true;
    if (target == GeoTarget::Studio) {
        if (show(_L("Bambu Studio was not found on this computer. Open Bambu Lab's download page?"), wxYES_NO | wxICON_INFORMATION) == wxID_YES)
            wxLaunchDefaultBrowser("https://bambulab.com/en/download/studio");
    } else if (show(any ? _L("Geo Slicer hands the print to Bambu Connect or Bambu Studio, and none of them was found on this computer. Bambu Connect is free and made by Bambu Lab. Open its page?") :
                          _L("Bambu Connect is not installed. It is a free program from Bambu Lab that sends prints from other slicers to your printer. Open its page?"),
                    wxYES_NO | wxICON_INFORMATION) == wxID_YES)
        wxLaunchDefaultBrowser("https://wiki.bambulab.com/en/software/bambu-connect");
    return false;
}

// What the user should look at before this plate is printed.
static std::vector<wxString> check_plate(PartPlate &plate)
{
    std::vector<wxString> out;
    const auto            add = [&out](const wxString &text) {
        if (!text.empty() && std::find(out.begin(), out.end(), text) == out.end())
            out.push_back(text);
    };
    const Print *print = plate.fff_print();
    if (print == nullptr)
        return out;
    const auto add_all = [&add](const PrintStateBase::StateWithWarnings &state) {
        for (const PrintStateBase::Warning &warning : state.warnings)
            if (warning.current && warning.message_id != int(PrintStateBase::SlicingInfillHighAccelNoise) && warning.message_id != int(PrintStateBase::SlicingAxisResult))
                add(_(from_u8(warning.message)));
    };
    for (int step = 0; step < int(psCount); ++step)
        add_all(print->step_state_with_warnings(PrintStep(step)));
    for (const PrintObject *object : print->objects()) {
        for (int step = 0; step < int(posCount); ++step)
            add_all(object->step_state_with_warnings(PrintObjectStep(step)));
        if (const auto field = object->axis_field(); field && field->active() && field->angle() > 10.5)
            add(wxString::Format(_L("The curved layers in %s get as steep as %.0f degrees. Up to 10 is recommended."), from_u8(object->model_object()->name), field->angle()));
    }
    return out;
}

GeoPrints::GeoPrints(wxWindow *parent) : wxPanel(parent, wxID_ANY)
{
    SetBackgroundColour(*wxWHITE);
    SetSizer(new wxBoxSizer(wxVERTICAL));
    m_dir = to_path(data_dir()) / "prints";
    load();
    m_timer.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent &) { wait(); });
}

bool GeoPrints::Show(bool show)
{
    const bool changed = wxPanel::Show(show);
    if (show && m_browser == nullptr)
        CallAfter([this]() { open(); });
    else if (show && changed)
        refresh();
    return changed;
}

void GeoPrints::open()
{
    if (m_browser != nullptr)
        return;
    m_browser = WebView::CreateWebView(this, wxString::Format("file://%s/web/geo/prints.html%s", from_u8(resources_dir()), wxGetApp().dark_mode() ? "?dark" : ""));
    if (m_browser == nullptr)
        return;
    GetSizer()->Add(m_browser, 1, wxEXPAND);
    Bind(wxEVT_WEBVIEW_SCRIPT_MESSAGE_RECEIVED, &GeoPrints::on_message, this, m_browser->GetId());
    Bind(wxEVT_WEBVIEW_NAVIGATING, &GeoPrints::on_navigating, this, m_browser->GetId());
    Layout();
}

// The page is local and has no links out.
void GeoPrints::on_navigating(wxWebViewEvent &evt)
{
    const wxString url = evt.GetURL().Lower();
    if (!(url.StartsWith("file:") && url.BeforeFirst('?').EndsWith("/web/geo/prints.html")) && !url.StartsWith("about:blank"))
        evt.Veto();
}

void GeoPrints::on_message(wxWebViewEvent &evt)
{
    try {
        const json        msg   = json::parse(std::string(evt.GetString().ToUTF8().data()));
        const std::string what  = msg.value("command", std::string());
        const std::string id    = msg.value("id", std::string());
        const int         index = msg.value("index", -1);
        // Leave the web view's callback first: most commands open a dialog.
        CallAfter([this, what, id, index]() { command(what, id, index); });
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "GeoPrints: bad message: " << e.what();
    }
}

void GeoPrints::command(const std::string &what, const std::string &id, int index)
{
    if (what == "geo_ready") { // also after the page was loaded again
        m_ready = true;
        m_pictures.clear();
        refresh();
        return;
    }
    if (m_busy)
        return;
    m_busy = true;
    if (what == "geo_print") {
        GeoTarget target = GeoTarget::Auto;
        if (find(id) != nullptr && find_program(target))
            send(id, target);
    } else if (what == "geo_queue") {
        if (find(id) != nullptr)
            m_queue.push_back(id);
    } else if (what == "geo_unqueue" && index >= 0 && index < int(m_queue.size()))
        m_queue.erase(size_t(index));
    else if (what == "geo_up" && index > 0 && index < int(m_queue.size()))
        std::swap(m_queue[size_t(index)], m_queue[size_t(index - 1)]);
    else if (what == "geo_next")
        next();
    else if (what == "geo_delete")
        remove(id);
    m_busy = false;
    save();
    refresh();
}

void GeoPrints::next()
{
    GeoTarget target = GeoTarget::Auto;
    if (m_queue.empty() || !find_program(target))
        return;
    const std::string id    = m_queue.front().get<std::string>();
    const json       *print = find(id);
    if (print == nullptr) {
        m_queue.erase(size_t(0));
        return;
    }
    const wxString question = wxString::Format(_L("Is the plate empty and clean? Then %s opens in %s, and you start it there."), from_u8(print->value("name", std::string())), program_name(target));
    if (show(question, wxYES_NO | wxICON_QUESTION, _L("Next print")) == wxID_YES && send(id, target))
        m_queue.erase(size_t(0));
}

void GeoPrints::remove(const std::string &id)
{
    for (size_t i = m_queue.size(); i-- > 0;)
        if (m_queue[i] == id)
            m_queue.erase(i);
    for (size_t i = 0; i < m_prints.size(); ++i)
        if (m_prints[i]["id"] == id) {
            boost::system::error_code ec;
            fs::remove(m_dir / to_path(m_prints[i]["file"].get<std::string>()), ec);
            fs::remove(m_dir / to_path(id + ".png"), ec);
            m_prints.erase(i);
            break;
        }
    if (m_last_id == id)
        m_last_id.clear();
}

void GeoPrints::start(GeoTarget target)
{
    Plater *plater = wxGetApp().plater();
    if (plater == nullptr || m_busy || m_timer.IsRunning())
        return;
    if (target == GeoTarget::Connect || target == GeoTarget::Studio)
        wxGetApp().app_config->set("geo_print_with", target == GeoTarget::Studio ? "studio" : "connect");
    if (!find_program(target))
        return;
    if (plater->only_gcode_mode() || plater->using_exported_file()) {
        show(_L("This file is already sliced. Open it in Bambu Studio or Bambu Connect to print it."), wxOK | wxICON_INFORMATION);
        return;
    }
    PartPlate *plate = plater->get_partplate_list().get_curr_plate();
    if (plate == nullptr || !plate->has_printable_instances()) {
        show(_L("Put a model on the plate first."), wxOK | wxICON_INFORMATION);
        return;
    }
    m_target = target;
    m_plate  = plater->get_partplate_list().get_curr_plate_index();
    m_idle   = 0;
    if (!plater->is_background_process_slicing()) {
        // The newest settings count, also those that were changed a moment ago.
        plater->apply_background_progress();
        if (plate->is_slice_result_ready_for_export()) {
            finish();
            return;
        }
        if (!wxGetApp().check_slice_version_policy())
            return;
        plater->update(false, true);
        wxPostEvent(plater, SimpleEvent(EVT_GLTOOLBAR_SLICE_PLATE));
        wxGetApp().mainframe->select_tab(size_t(MainFrame::tpPreview));
    }
    m_timer.Start(300);
}

// Runs while the plate is being sliced.
void GeoPrints::wait()
{
    Plater *plater = wxGetApp().plater();
    if (plater == nullptr || plater->get_partplate_list().get_curr_plate_index() != m_plate) {
        m_timer.Stop(); // the user went on to something else
        return;
    }
    if (plater->is_background_process_slicing()) {
        m_idle = 0;
        return;
    }
    PartPlate *plate = plater->get_partplate_list().get_curr_plate();
    if (plate != nullptr && plate->is_slice_result_ready_for_export()) {
        m_timer.Stop();
        finish();
        return;
    }
    if (++m_idle < 15) // slicing starts and ends a little later than it says
        return;
    m_timer.Stop();
    const bool outside = plate != nullptr && plate->is_slice_result_valid() && plate->get_slice_result() != nullptr && plate->get_slice_result()->toolpath_outside;
    show(outside ? _L("Part of the print is outside the plate. Move the model and try again.") :
                   _L("The plate was not sliced, so nothing was sent. The message in the corner says why. Often a model is over the edge of the plate."),
         wxOK | wxICON_WARNING);
}

void GeoPrints::finish()
{
    PartPlate *plate = wxGetApp().plater()->get_partplate_list().get_curr_plate();
    m_busy           = true;
    const auto done  = [this]() { m_busy = false; };
    if (const std::vector<wxString> warnings = check_plate(*plate); !warnings.empty()) {
        wxString text = _L("Look at this before you print:");
        for (const wxString &warning : warnings)
            text += "\n\n- " + warning;
        text += "\n\n" + (m_target == GeoTarget::Queue ? _L("Add it to the queue anyway?") : _L("Go on anyway?"));
        if (show(text, wxYES_NO | wxICON_WARNING, _L("Check")) != wxID_YES) {
            done();
            return;
        }
    }
    const std::string id = store();
    if (!id.empty()) {
        if (m_target == GeoTarget::Queue) {
            m_queue.push_back(id);
            wxGetApp().plater()->get_notification_manager()->push_notification(NotificationType::CustomNotification, NotificationManager::NotificationLevel::RegularNotificationLevel,
                                                                              into_u8(wxString::Format(_L("Added to the queue in the Prints tab. Waiting prints: %d"), int(m_queue.size()))));
        } else
            send(id, m_target);
        save();
        refresh();
    }
    done();
}

json GeoPrints::hand_on(const std::string &where, bool accept_warnings)
{
    Plater    *plater = wxGetApp().plater();
    PartPlate *plate  = plater->get_partplate_list().get_curr_plate();
    GeoTarget  target = where == "connect" ? GeoTarget::Connect : where == "studio" ? GeoTarget::Studio : where == "koe" ? GeoTarget::Queue : installed_program();
    if (m_busy || m_timer.IsRunning())
        throw std::runtime_error("The Prints tab is busy with another print, or a question is open on the screen");
    if (target == GeoTarget::Auto || (target == GeoTarget::Connect && !bambu_connect_installed()) || (target == GeoTarget::Studio && find_bambu_studio().empty()))
        throw std::runtime_error("Bambu Connect or Bambu Studio was not found on this computer");
    if (plater->only_gcode_mode() || plater->using_exported_file())
        throw std::runtime_error("This file is already sliced");
    plater->apply_background_progress();
    if (plate == nullptr || !plate->is_slice_result_ready_for_export())
        throw std::runtime_error("The plate is not sliced, or part of the print is outside the plate");
    json warnings = json::array();
    for (const wxString &warning : check_plate(*plate))
        warnings.push_back(into_u8(warning));
    json out = {{"advarsler", warnings}, {"sendt", false}, {"til", target == GeoTarget::Queue ? std::string("the queue") : into_u8(program_name(target))}};
    if (!warnings.empty() && !accept_warnings)
        return out;
    m_plate              = plater->get_partplate_list().get_curr_plate_index();
    m_busy               = true;
    const std::string id = store();
    if (!id.empty()) {
        if (target == GeoTarget::Queue) {
            m_queue.push_back(id);
            out["sendt"] = true;
        } else
            out["sendt"] = send(id, target);
        out["id"] = id;
        save();
        refresh();
    }
    m_busy = false;
    return out;
}

// The small picture of the plate that is inside the finished file.
static wxImage read_picture(const fs::path &file, int plate)
{
    wxImage        image;
    mz_zip_archive zip;
    mz_zip_zero_struct(&zip);
    if (!open_zip_reader(&zip, to_text(file)))
        return image;
    size_t size = 0;
    if (void *data = mz_zip_reader_extract_file_to_heap(&zip, ("Metadata/plate_" + std::to_string(plate) + ".png").c_str(), &size, 0); data != nullptr) {
        wxMemoryInputStream in(data, size);
        image.LoadFile(in, wxBITMAP_TYPE_PNG);
        mz_free(data);
    }
    close_zip_reader(&zip);
    return image;
}

// Saves the sliced plate as a finished print. Returns its id, or nothing after telling the user why.
std::string GeoPrints::store()
{
    Plater    *plater = wxGetApp().plater();
    PartPlate *plate  = plater->get_partplate_list().get_curr_plate();
    try {
        boost::system::error_code ec;
        const fs::path    gcode = to_path(plate->get_tmp_gcode_path());
        const std::string key   = std::to_string(m_plate) + " " + std::to_string(plate->get_slice_result()->id) + " " + std::to_string(fs::last_write_time(gcode, ec)) + " " + std::to_string(fs::file_size(gcode, ec));
        if (!ec && key == m_last_key && find(m_last_id) != nullptr)
            return m_last_id;

        std::string name = "Geo Slicer print";
        if (const ModelObjectPtrs objects = plate->get_objects_on_this_plate(); !objects.empty())
            name = file_name(into_u8(wxString(to_path(objects.front()->name).stem().wstring())));
        fs::create_directories(m_dir);
        std::string id = into_u8(wxDateTime::Now().Format("%Y%m%d-%H%M%S"));
        while (find(id) != nullptr)
            id += "b";
        const std::string file = name + " " + id + ".gcode.3mf";
        if (plater->export_3mf(m_dir / to_path(file), SaveStrategy::Silence | SaveStrategy::SplitModel | SaveStrategy::WithGcode | SaveStrategy::SkipModel, m_plate) < 0 ||
            !fs::exists(m_dir / to_path(file), ec))
            throw std::runtime_error("export failed");
        if (wxImage picture = read_picture(m_dir / to_path(file), m_plate + 1); picture.IsOk())
            picture.Rescale(240, 240, wxIMAGE_QUALITY_HIGH).SaveFile(wxString((m_dir / to_path(id + ".png")).wstring()), wxBITMAP_TYPE_PNG);

        json print;
        print["id"]      = id;
        print["name"]    = name;
        print["file"]    = file;
        print["when"]    = (long long)(std::time(nullptr));
        print["minutes"] = int(std::lround(plate->get_slice_result()->print_statistics.modes[0].time / 60.f));
        print["grams"]   = std::round(plate->fff_print()->print_statistics().total_weight * 10.) / 10.;
        print["opened"]  = 0;
        m_prints.insert(m_prints.begin(), print);
        for (size_t i = m_prints.size(); m_prints.size() > MAX_PRINTS && i-- > 1;)
            if (const std::string old = m_prints[i]["id"]; std::find(m_queue.begin(), m_queue.end(), json(old)) == m_queue.end())
                remove(old);
        m_last_key = key;
        m_last_id  = id;
        return id;
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "GeoPrints: could not save the print: " << e.what();
    }
    show(_L("The print could not be saved."), wxOK | wxICON_ERROR);
    return {};
}

// Opens a finished print in Bambu Lab's own program, which has the login and the printer.
bool GeoPrints::send(const std::string &id, GeoTarget target)
{
    json *print = find(id);
    if (print == nullptr)
        return false;
    const fs::path            file = m_dir / to_path((*print)["file"].get<std::string>());
    boost::system::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        show(_L("The file of this print is gone. Slice the model again."), wxOK | wxICON_WARNING);
        return false;
    }
    bool ok;
    if (target == GeoTarget::Studio)
        ok = wxExecute("\"" + wxString(find_bambu_studio().wstring()) + "\" \"" + wxString(file.wstring()) + "\"", wxEXEC_ASYNC) != 0;
    else
        ok = open_link(from_u8("bambu-connect://import-file?path=" + Http::url_encode(to_text(file)) + "&name=" + Http::url_encode((*print)["name"].get<std::string>()) + "&version=1.0.0"));
    if (!ok) {
        show(wxString::Format(_L("%s could not be started."), program_name(target)), wxOK | wxICON_ERROR);
        return false;
    }
    (*print)["opened"]      = print->value("opened", 0) + 1;
    (*print)["opened_when"] = (long long)(std::time(nullptr));
    return true;
}

json *GeoPrints::find(const std::string &id)
{
    for (json &print : m_prints)
        if (print["id"] == id)
            return &print;
    return nullptr;
}

void GeoPrints::load()
{
    try {
        boost::nowide::ifstream in(to_text(m_dir / "prints.json"));
        if (!in.good())
            return;
        const json                all = json::parse(in);
        boost::system::error_code ec;
        for (const json &print : all.at("prints"))
            if (const std::string id = print.value("id", std::string()), file = print.value("file", std::string());
                is_plain(id) && is_plain(file) && print.value("name", json()).is_string() && find(id) == nullptr && fs::is_regular_file(m_dir / to_path(file), ec))
                m_prints.push_back(print);
        for (const json &id : all.at("queue"))
            if (id.is_string() && find(id.get<std::string>()) != nullptr)
                m_queue.push_back(id);
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "GeoPrints: could not read the list: " << e.what();
    }
}

void GeoPrints::save()
{
    try {
        // Write next to the list and swap, so that a crash never leaves half a list.
        fs::create_directories(m_dir);
        const fs::path file = m_dir / "prints.json", temp = m_dir / "prints.json.new";
        {
            boost::nowide::ofstream out(to_text(temp));
            out << json{{"prints", m_prints}, {"queue", m_queue}}.dump(1);
            if (!out.good())
                throw std::runtime_error("could not write");
        }
        fs::rename(temp, file);
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "GeoPrints: could not save the list: " << e.what();
    }
}

void GeoPrints::refresh()
{
    if (m_browser == nullptr || !m_ready)
        return;
    const GeoTarget program = installed_program();
    const json      state   = {{"prints", m_prints}, {"queue", m_queue}, {"program", program == GeoTarget::Auto ? std::string() : into_u8(program_name(program))}};
    WebView::RunScript(m_browser, from_u8("window.geoState && window.geoState(" + state.dump() + ")"));
    for (const json &print : m_prints) {
        const std::string id = print["id"];
        if (!m_pictures.insert(id).second)
            continue;
        boost::nowide::ifstream in(to_text(m_dir / to_path(id + ".png")), std::ios::binary);
        const std::string       data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (data.empty())
            continue;
        namespace b64 = boost::beast::detail::base64;
        std::string text(b64::encoded_size(data.size()), '\0');
        text.resize(b64::encode(&text[0], data.data(), data.size()));
        WebView::RunScript(m_browser, from_u8("window.geoPicture && window.geoPicture(" + json(id).dump() + ",\"" + text + "\")"));
    }
}

void geo_print(GeoTarget target)
{
    if (MainFrame *frame = wxGetApp().mainframe; frame != nullptr && frame->geo_prints() != nullptr)
        frame->geo_prints()->start(target);
}

}} // namespace Slic3r::GUI
