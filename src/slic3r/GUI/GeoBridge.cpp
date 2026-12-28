#include "GeoBridge.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <stdexcept>
#include <vector>

#include <boost/algorithm/string.hpp>
#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>

#include <nlohmann/json.hpp>

#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Utils.hpp"

#include "Event.hpp"
#include "GLToolbar.hpp"
#include "GUI.hpp"
#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "PartPlate.hpp"
#include "Plater.hpp"
#include "Tab.hpp"

namespace Slic3r { namespace GUI {

namespace fs = boost::filesystem;
using nlohmann::json;

static fs::path to_path(const std::string &utf8) { return fs::path(from_u8(utf8).ToStdWstring()); }
static std::string to_text(const fs::path &path) { return into_u8(wxString(path.wstring())); }

// Settings that run programs, talk to a print server or replace the printer's own G-code stay out of reach.
static bool locked_key(const std::string &key)
{
    return key == "post_process" || boost::ends_with(key, "_gcode") || boost::ends_with(key, "_gcodes") || boost::starts_with(key, "print_host") ||
           boost::starts_with(key, "printhost") || boost::starts_with(key, "bbl_");
}

static Preset::Type preset_type(const std::string &name)
{
    if (name == "print")
        return Preset::TYPE_PRINT;
    if (name == "filament")
        return Preset::TYPE_FILAMENT;
    if (name == "printer")
        return Preset::TYPE_PRINTER;
    throw std::runtime_error("Typen skal være print, filament eller printer");
}

static PresetCollection &collection(Preset::Type type)
{
    PresetBundle &bundle = *wxGetApp().preset_bundle;
    if (type == Preset::TYPE_PRINT)
        return bundle.prints;
    if (type == Preset::TYPE_FILAMENT)
        return bundle.filaments;
    return bundle.printers;
}

static json status()
{
    Plater    *plater = wxGetApp().plater();
    json       out;
    json       objects = json::array();
    int        nr      = 1;
    for (const ModelObject *obj : plater->model().objects) {
        json one = {{"nr", nr++}, {"navn", obj->name}, {"antal", obj->instances.size()}};
        if (!obj->instances.empty()) {
            const BoundingBoxf3 box  = obj->instance_bounding_box(0);
            const Vec3d         size = box.size(), mid = box.center();
            one["maal_mm"] = {std::round(size.x() * 100) / 100, std::round(size.y() * 100) / 100, std::round(size.z() * 100) / 100};
            one["midt_mm"] = {std::round(mid.x() * 100) / 100, std::round(mid.y() * 100) / 100};
        }
        objects.push_back(one);
    }
    out["ting"]     = objects;
    out["printer"]  = wxGetApp().preset_bundle->printers.get_edited_preset().name;
    out["print"]    = wxGetApp().preset_bundle->prints.get_edited_preset().name;
    out["filament"] = wxGetApp().preset_bundle->filament_presets;

    PartPlate *plate   = plater->get_partplate_list().get_curr_plate();
    const bool slicing = plater->is_background_process_slicing();
    out["beregner"]    = slicing;
    const bool ready   = !slicing && plate != nullptr && plate->is_slice_result_valid();
    out["beregnet"]    = ready;
    if (ready) {
        out["klar_til_print"] = plate->is_slice_result_ready_for_print();
        if (plate->get_slice_result() != nullptr)
            out["minutter"] = int(std::lround(plate->get_slice_result()->print_statistics.modes[0].time / 60.f));
        if (plate->fff_print() != nullptr)
            out["gram"] = std::round(plate->fff_print()->print_statistics().total_weight * 100) / 100;
    }
    return out;
}

static size_t object_index(const json &req)
{
    const int nr = req.value("nr", 0);
    if (nr < 1 || size_t(nr) > wxGetApp().plater()->model().objects.size())
        throw std::runtime_error("Der er ingen ting med det nummer på pladen");
    return size_t(nr - 1);
}

static json change_object(const json &req)
{
    Plater      *plater = wxGetApp().plater();
    const size_t idx    = object_index(req);
    plater->take_snapshot(std::string("Geo: change object"));
    ModelObject *obj = plater->model().objects[idx];

    const double scale = req.value("skala", 100.0);
    if (scale < 1.0 || scale > 10000.0)
        throw std::runtime_error("Skala skal være 1 til 10000 procent");
    if (scale != 100.0)
        obj->scale(scale / 100.0);
    const std::pair<const char *, Axis> turns[] = {{"drej_x", X}, {"drej_y", Y}, {"drej_z", Z}};
    for (const auto &turn : turns) {
        const double angle = req.value(turn.first, 0.0);
        if (angle != 0.0)
            obj->rotate(angle * PI / 180.0, turn.second);
    }
    obj->invalidate_bounding_box();
    if (!obj->instances.empty() && (req.contains("x") || req.contains("y"))) {
        const Vec3d mid = obj->instance_bounding_box(0).center();
        obj->translate_instances(Vec3d(req.value("x", mid.x()) - mid.x(), req.value("y", mid.y()) - mid.y(), 0.0));
        obj->invalidate_bounding_box();
    }
    plater->changed_objects(std::vector<size_t>{idx});
    return status();
}

static json set_config(const json &req)
{
    const Preset::Type type = preset_type(req.value("type", std::string("print")));
    Tab               *tab  = wxGetApp().get_tab(type);
    if (tab == nullptr || !req.contains("vaerdier") || !req["vaerdier"].is_object())
        throw std::runtime_error("Der er ingen indstillinger at ændre");
    DynamicPrintConfig conf = collection(type).get_edited_preset().config;
    for (const auto &item : req["vaerdier"].items()) {
        if (locked_key(item.key()))
            throw std::runtime_error("Den indstilling er låst: " + item.key());
        if (!conf.has(item.key()))
            throw std::runtime_error("Kender ikke indstillingen: " + item.key());
        const std::string value = item.value().is_string() ? item.value().get<std::string>() : item.value().is_boolean() ? (item.value().get<bool>() ? "1" : "0") : item.value().dump();
        try {
            conf.set_deserialize_strict(item.key(), value);
        } catch (const std::exception &) {
            throw std::runtime_error("Værdien passer ikke til " + item.key() + ": " + value);
        }
    }
    tab->load_config(conf);
    json now = json::object();
    const DynamicPrintConfig &after = collection(type).get_edited_preset().config;
    for (const auto &item : req["vaerdier"].items())
        now[item.key()] = after.opt_serialize(item.key());
    return now;
}

static json find_config(const json &req)
{
    const Preset::Type       type = preset_type(req.value("type", std::string("print")));
    const std::string        text = boost::to_lower_copy(req.value("soeg", std::string()));
    const DynamicPrintConfig &conf = collection(type).get_edited_preset().config;
    json                     out  = json::object();
    for (const std::string &key : conf.keys())
        if (!locked_key(key) && (text.empty() || key.find(text) != std::string::npos))
            out[key] = conf.opt_serialize(key);
    return out;
}

static json list_presets(const json &req)
{
    json out = json::array();
    for (const Preset &preset : collection(preset_type(req.value("type", std::string("print")))).get_presets())
        if (preset.is_visible && preset.is_compatible)
            out.push_back(preset.name);
    return out;
}

static json export_file(const json &req)
{
    Plater    *plater = wxGetApp().plater();
    fs::path   file   = to_path(req.value("fil", std::string()));
    const bool gcode  = boost::iends_with(to_text(file), ".gcode.3mf");
    if (!file.is_absolute() || !boost::iends_with(to_text(file), ".3mf") || !fs::is_directory(file.parent_path()))
        throw std::runtime_error("Filen skal have en fuld sti, ligge i en mappe, der findes, og ende på .3mf");
    if (fs::exists(file))
        throw std::runtime_error("Der ligger allerede en fil med det navn");
    int result;
    if (gcode) {
        PartPlate *plate = plater->get_partplate_list().get_curr_plate();
        if (plater->is_background_process_slicing() || plate == nullptr || !plate->is_slice_result_ready_for_export())
            throw std::runtime_error("Pladen er ikke beregnet færdig, eller den har fejl");
        result = plater->export_3mf(file, SaveStrategy::Silence | SaveStrategy::SplitModel | SaveStrategy::WithGcode | SaveStrategy::SkipModel,
                                    plater->get_partplate_list().get_curr_plate_index());
    } else
        result = plater->export_3mf(file, SaveStrategy::Silence | SaveStrategy::SplitModel | SaveStrategy::ShareMesh);
    if (result < 0 || !fs::exists(file))
        throw std::runtime_error("Filen kunne ikke gemmes");
    return {{"gemt", to_text(file)}};
}

size_t GeoBridge::load_model(const fs::path &file, bool spiral)
{
    const std::vector<size_t> added = wxGetApp().plater()->load_files(std::vector<fs::path>{file}, LoadStrategy::LoadModel);
    if (!added.empty() && spiral) {
        if (Tab *tab = wxGetApp().get_tab(Preset::TYPE_PRINT)) {
            DynamicPrintConfig conf = wxGetApp().preset_bundle->prints.get_edited_preset().config;
            conf.set_key_value("spiral_mode", new ConfigOptionBool(true));
            tab->load_config(conf);
        }
    }
    return added.size();
}

GeoBridge::GeoBridge()
{
    const fs::path base = fs::path(from_u8(data_dir()).ToStdWstring()) / "geo-bro";
    m_in  = base / "ind";
    m_out = base / "ud";
    boost::system::error_code ec;
    // Requests from before this start are too old to act on.
    fs::remove_all(m_in, ec);
    fs::remove_all(m_out, ec);
    fs::create_directories(m_in, ec);
    fs::create_directories(m_out, ec);
    m_timer.SetOwner(this);
    Bind(wxEVT_TIMER, &GeoBridge::on_timer, this);
    m_timer.Start(300);
}

GeoBridge::~GeoBridge() { m_timer.Stop(); }

json GeoBridge::handle(const json &req)
{
    Plater           *plater = wxGetApp().plater();
    const std::string what   = req.value("goer", std::string());
    if (plater == nullptr || wxGetApp().mainframe == nullptr)
        throw std::runtime_error("Programmet er ikke klar endnu");
    if (what == "status")
        return status();
    if (what == "find")
        return find_config(req);
    if (what == "profiler")
        return list_presets(req);
    if (plater->is_background_process_slicing())
        throw std::runtime_error("Programmet er ved at beregne. Vent, til det er færdigt.");

    if (what == "aabn") {
        const fs::path file = to_path(req.value("fil", std::string()));
        const std::string ext = boost::to_lower_copy(to_text(file.extension()));
        if (!file.is_absolute() || !fs::is_regular_file(file) || (ext != ".stl" && ext != ".3mf" && ext != ".obj" && ext != ".step" && ext != ".stp"))
            throw std::runtime_error("Kan ikke åbne filen");
        wxGetApp().mainframe->select_tab(size_t(MainFrame::tp3DEditor));
        if (load_model(file, req.value("spiral", false)) == 0)
            throw std::runtime_error("Der kom ikke noget ind på pladen");
        return status();
    }
    if (what == "aendr")
        return change_object(req);
    if (what == "fjern") {
        plater->take_snapshot(std::string("Geo: remove object"));
        plater->delete_object_from_model(object_index(req));
        return status();
    }
    if (what == "indstil")
        return set_config(req);
    if (what == "vaelg") {
        const Preset::Type type = preset_type(req.value("type", std::string("print")));
        const std::string  name = req.value("navn", std::string());
        const Preset      *found = collection(type).find_preset(name);
        Tab               *tab  = wxGetApp().get_tab(type);
        if (found == nullptr || !found->is_visible || !found->is_compatible || tab == nullptr)
            throw std::runtime_error("Kender ikke profilen: " + name);
        if (!tab->select_preset(name))
            throw std::runtime_error("Profilen blev ikke valgt");
        return status();
    }
    if (what == "opstil") {
        plater->arrange();
        return {{"ok", true}};
    }
    if (what == "fortryd") {
        plater->undo();
        return status();
    }
    if (what == "beregn") {
        if (plater->model().objects.empty())
            throw std::runtime_error("Pladen er tom");
        if (!wxGetApp().check_slice_version_policy())
            throw std::runtime_error("Programmet må ikke beregne lige nu");
        plater->update(true, true);
        wxPostEvent(plater, SimpleEvent(EVT_GLTOOLBAR_SLICE_PLATE));
        return {{"ok", true}};
    }
    if (what == "gem")
        return export_file(req);
    throw std::runtime_error("Kender ikke kommandoen");
}

void GeoBridge::on_timer(wxTimerEvent &)
{
    // A command may open a dialog, and the timer keeps running behind it.
    if (m_busy)
        return;
    boost::system::error_code ec;
    fs::path                  next;
    for (fs::directory_iterator it(m_in, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".json" && (next.empty() || it->path().filename() < next.filename()))
            next = it->path();
    if (next.empty())
        return;

    m_busy = true;
    json answer;
    try {
        std::string text;
        {
            if (fs::file_size(next) > 1024 * 1024)
                throw std::runtime_error("Beskeden er for stor");
            boost::nowide::ifstream in(into_u8(wxString(next.wstring())), std::ios::binary);
            std::ostringstream      all;
            all << in.rdbuf();
            text = all.str();
        }
        // Removing the request tells the connector that somebody is home.
        fs::remove(next);
        answer = {{"ok", true}, {"svar", handle(json::parse(text))}};
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(warning) << "GeoBridge: " << e.what();
        fs::remove(next, ec);
        answer = {{"ok", false}, {"fejl", e.what()}};
    }
    try {
        const fs::path file = m_out / next.filename();
        fs::path       temp = file;
        temp += ".tmp";
        {
            boost::nowide::ofstream out(into_u8(wxString(temp.wstring())), std::ios::binary);
            out << answer.dump(-1, ' ', false, json::error_handler_t::replace);
        }
        fs::rename(temp, file);
    } catch (const std::exception &e) {
        BOOST_LOG_TRIVIAL(error) << "GeoBridge: could not answer: " << e.what();
    }
    m_busy = false;
}

}} // namespace Slic3r::GUI
