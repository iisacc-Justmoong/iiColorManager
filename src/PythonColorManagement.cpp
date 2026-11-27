#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include "ColorManagement.h"

#include <array>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace iiColorManager;
namespace {
// Owns new Python references; all input mappings and their values are borrowed.
struct PyDeleter { void operator()(PyObject* p) const { Py_XDECREF(p); } };
using PyRef = std::unique_ptr<PyObject, PyDeleter>;
[[noreturn]] void bad(const std::string& message) { throw std::invalid_argument(message); }
PyObject* field(PyObject* mapping, const char* name, bool required = false) {
    if (!mapping || !PyDict_Check(mapping)) bad("Expected a dictionary");
    auto* value = PyDict_GetItemString(mapping, name);
    if (!value && required) bad(std::string("Missing field: ") + name);
    return value;
}
std::string stringValue(PyObject* value, const char* label) {
    if (!value || !PyUnicode_Check(value)) bad(std::string(label) + " must be a string");
    Py_ssize_t length = 0;
    auto* text = PyUnicode_AsUTF8AndSize(value, &length);
    if (!text) bad(std::string("Invalid string: ") + label);
    return {text, static_cast<std::size_t>(length)};
}
std::string stringField(PyObject* mapping, const char* key, const std::string& fallback = {}) {
    auto* v = field(mapping, key);
    return v ? stringValue(v, key) : fallback;
}
double number(PyObject* value) {
    double result = PyFloat_AsDouble(value);
    if (PyErr_Occurred()) bad("Expected a number");
    return result;
}
unsigned integer(PyObject* value, const char* label) {
    if (!value) bad(std::string("Missing integer: ") + label);
    auto result = PyLong_AsUnsignedLong(value);
    if (PyErr_Occurred() || result > std::numeric_limits<unsigned>::max()) bad(std::string("Invalid integer: ") + label);
    return static_cast<unsigned>(result);
}
bool boolean(PyObject* value, bool fallback = false) {
    if (!value) return fallback;
    int result = PyObject_IsTrue(value);
    if (result < 0) bad("Invalid boolean");
    return result != 0;
}
PyRef sequence(PyObject* value, const char* label) {
    PyRef result(PySequence_Fast(value, label));
    if (!result) bad(label);
    return result;
}
ProfileData readProfile(PyObject* value) {
    if (!value || value == Py_None) return {};
    ProfileData result;
    result.id = stringField(value, "id");
    auto* bytes = field(value, "bytes");
    if (!bytes) return result;
    if (!PyBytes_Check(bytes)) bad("Profile bytes must be bytes");
    auto* begin = reinterpret_cast<const std::uint8_t*>(PyBytes_AS_STRING(bytes));
    result.bytes.assign(begin, begin + PyBytes_GET_SIZE(bytes));
    return result;
}
DocumentColorMode readMode(const std::string& mode) {
    if (mode == "bitmap") return DocumentColorMode::Bitmap;
    if (mode == "gray") return DocumentColorMode::Gray;
    if (mode == "duotone") return DocumentColorMode::Duotone;
    if (mode == "indexed") return DocumentColorMode::Indexed;
    if (mode == "rgb") return DocumentColorMode::Rgb;
    if (mode == "cmyk") return DocumentColorMode::Cmyk;
    if (mode == "lab") return DocumentColorMode::Lab;
    if (mode == "multichannel") return DocumentColorMode::Multichannel;
    bad("Unknown document color mode");
}
const char* modeName(DocumentColorMode mode) {
    switch (mode) {
    case DocumentColorMode::Bitmap: return "bitmap"; case DocumentColorMode::Gray: return "gray";
    case DocumentColorMode::Duotone: return "duotone"; case DocumentColorMode::Indexed: return "indexed";
    case DocumentColorMode::Rgb: return "rgb"; case DocumentColorMode::Cmyk: return "cmyk";
    case DocumentColorMode::Lab: return "lab"; case DocumentColorMode::Multichannel: return "multichannel";
    }
    bad("Unknown document color mode");
}
RenderingIntent readIntent(PyObject* value) {
    if (!value) return RenderingIntent::RelativeColorimetric;
    auto text = stringValue(value, "intent");
    if (text == "perceptual") return RenderingIntent::Perceptual;
    if (text == "relative") return RenderingIntent::RelativeColorimetric;
    if (text == "saturation") return RenderingIntent::Saturation;
    if (text == "absolute") return RenderingIntent::AbsoluteColorimetric;
    bad("Unknown rendering intent");
}
const char* intentName(RenderingIntent intent) {
    switch (intent) {
    case RenderingIntent::Perceptual: return "perceptual";
    case RenderingIntent::RelativeColorimetric: return "relative";
    case RenderingIntent::Saturation: return "saturation";
    case RenderingIntent::AbsoluteColorimetric: return "absolute";
    }
    bad("Unknown rendering intent");
}
std::vector<double> readNumbers(PyObject* value) {
    if (!value) return {};
    auto values = sequence(value, "Expected a sequence of numbers");
    std::vector<double> result;
    const auto n = PySequence_Fast_GET_SIZE(values.get());
    result.reserve(static_cast<std::size_t>(n));
    for (Py_ssize_t i = 0; i < n; ++i) result.push_back(number(PySequence_Fast_GET_ITEM(values.get(), i)));
    return result;
}
std::array<double, 3> readTriple(PyObject* value) {
    auto values = readNumbers(value);
    if (values.size() != 3) bad("Expected exactly three color components");
    return {values[0], values[1], values[2]};
}
std::vector<Ink> readInks(PyObject* value) {
    std::vector<Ink> result;
    if (!value) return result;
    auto inks = sequence(value, "Expected a sequence of inks");
    for (Py_ssize_t i = 0; i < PySequence_Fast_GET_SIZE(inks.get()); ++i) {
        auto* item = PySequence_Fast_GET_ITEM(inks.get(), i);
        Ink ink;
        ink.name = stringField(item, "name");
        ink.lab = readTriple(field(item, "lab", true));
        auto curve = sequence(field(item, "curve", true), "Expected an ink curve");
        for (Py_ssize_t j = 0; j < PySequence_Fast_GET_SIZE(curve.get()); ++j) {
            auto pair = readNumbers(PySequence_Fast_GET_ITEM(curve.get(), j));
            if (pair.size() != 2) bad("Curve points need two values");
            ink.curve.push_back({pair[0], pair[1]});
        }
        result.push_back(std::move(ink));
    }
    return result;
}
std::vector<std::array<double, 3>> readPalette(PyObject* value) {
    std::vector<std::array<double, 3>> result;
    if (!value) return result;
    auto colors = sequence(value, "Expected a palette");
    for (Py_ssize_t i = 0; i < PySequence_Fast_GET_SIZE(colors.get()); ++i) result.push_back(readTriple(PySequence_Fast_GET_ITEM(colors.get(), i)));
    return result;
}
ColorImage readImage(PyObject* value) {
    ColorImage image;
    image.width = integer(field(value, "width", true), "width");
    image.height = integer(field(value, "height", true), "height");
    image.mode = readMode(stringField(value, "mode", "rgb"));
    image.channels = integer(field(value, "channels", true), "channels");
    image.samples = readNumbers(field(value, "samples", true));
    image.alpha = readNumbers(field(value, "alpha"));
    image.palette = readPalette(field(value, "palette"));
    image.inks = readInks(field(value, "inks"));
    return image;
}
DocumentColorPolicy readPolicy(PyObject* value) {
    if (!value || value == Py_None) return {};
    return {stringField(value, "profile_id"), readIntent(field(value, "intent")), boolean(field(value, "black_point_compensation"))};
}
ColorDocument readDocument(PyObject* value) {
    return {readImage(field(value, "image", true)), readPolicy(field(value, "policy"))};
}
void set(PyObject* dict, const char* key, PyObject* owned) {
    PyRef value(owned);
    if (!value || PyDict_SetItemString(dict, key, value.get()) < 0) throw std::runtime_error("Python allocation failed");
}
PyObject* pyString(const std::string& s) { return PyUnicode_FromStringAndSize(s.data(), static_cast<Py_ssize_t>(s.size())); }
PyObject* pyNumbers(const std::vector<double>& values) {
    PyRef result(PyList_New(static_cast<Py_ssize_t>(values.size())));
    if (!result) throw std::runtime_error("Python allocation failed");
    for (std::size_t i = 0; i < values.size(); ++i) {
        auto* item = PyFloat_FromDouble(values[i]);
        if (!item) throw std::runtime_error("Python allocation failed");
        PyList_SET_ITEM(result.get(), static_cast<Py_ssize_t>(i), item);
    }
    return result.release();
}
PyObject* pyTriple(const std::array<double, 3>& value) { return pyNumbers({value[0], value[1], value[2]}); }
PyObject* pyProfile(const ProfileData& profile) {
    PyRef result(PyDict_New());
    set(result.get(), "id", pyString(profile.id));
    set(result.get(), "bytes", PyBytes_FromStringAndSize(reinterpret_cast<const char*>(profile.bytes.data()), static_cast<Py_ssize_t>(profile.bytes.size())));
    return result.release();
}
PyObject* pyDescriptor(const ColorProfileDescriptor& d) {
    PyRef result(PyDict_New());
    set(result.get(), "id", pyString(d.id)); set(result.get(), "description", pyString(d.description));
    set(result.get(), "color_space", pyString(d.colorSpace)); set(result.get(), "connection_space", pyString(d.connectionSpace));
    set(result.get(), "device_class", pyString(d.deviceClass)); set(result.get(), "version", PyFloat_FromDouble(d.version));
    set(result.get(), "channels", PyLong_FromUnsignedLong(d.channels));
    return result.release();
}
PyObject* pyImage(const ColorImage& image) {
    PyRef result(PyDict_New());
    set(result.get(), "width", PyLong_FromUnsignedLong(image.width)); set(result.get(), "height", PyLong_FromUnsignedLong(image.height));
    set(result.get(), "mode", PyUnicode_FromString(modeName(image.mode))); set(result.get(), "channels", PyLong_FromUnsignedLong(image.channels));
    set(result.get(), "samples", pyNumbers(image.samples)); set(result.get(), "alpha", pyNumbers(image.alpha));
    PyRef palette(PyList_New(0));
    for (auto& color : image.palette) { PyRef item(pyTriple(color)); if (PyList_Append(palette.get(), item.get()) < 0) throw std::runtime_error("Python allocation failed"); }
    set(result.get(), "palette", palette.release());
    PyRef inks(PyList_New(0));
    for (auto& ink : image.inks) {
        PyRef item(PyDict_New()); set(item.get(), "name", pyString(ink.name)); set(item.get(), "lab", pyTriple(ink.lab));
        PyRef points(PyList_New(0));
        for (auto& point : ink.curve) { PyRef pair(pyNumbers({point.input, point.output})); if (PyList_Append(points.get(), pair.get()) < 0) throw std::runtime_error("Python allocation failed"); }
        set(item.get(), "curve", points.release());
        if (PyList_Append(inks.get(), item.get()) < 0) throw std::runtime_error("Python allocation failed");
    }
    set(result.get(), "inks", inks.release());
    return result.release();
}
PyObject* pyDocument(const ColorDocument& document) {
    PyRef result(PyDict_New()), policy(PyDict_New());
    set(policy.get(), "profile_id", pyString(document.policy.profileId));
    set(policy.get(), "intent", PyUnicode_FromString(intentName(document.policy.intent)));
    set(policy.get(), "black_point_compensation", PyBool_FromLong(document.policy.blackPointCompensation));
    set(result.get(), "image", pyImage(document.image)); set(result.get(), "policy", policy.release());
    return result.release();
}
template<class T> T checked(ColorResult<T> result) {
    if (!result) bad(result.error().message);
    return std::move(*result);
}
ProofRequest readProof(PyObject* request) {
    return {readImage(field(request, "image", true)), readProfile(field(request, "source_profile", true)),
        readProfile(field(request, "display_profile", true)), readProfile(field(request, "proof_profile", true)),
        readIntent(field(request, "intent")), readIntent(field(request, "proof_intent")), boolean(field(request, "black_point_compensation"))};
}
// Exactly one Python dispatch function invokes the selected value-oriented object.
PyObject* execute(PyObject*, PyObject* args) {
    const char* operation = nullptr;
    PyObject* request = nullptr;
    if (!PyArg_ParseTuple(args, "sO", &operation, &request)) return nullptr;
    try {
        const std::string op(operation);
        if (op == "parse") return pyDescriptor(checked(IccProfileParser{}.execute(readProfile(request))));
        if (op == "catalog") {
            CatalogRequest input;
            auto action = stringField(request, "action", "list");
            if (action == "list") input.action = CatalogAction::List;
            else if (action == "find") input.action = CatalogAction::Find;
            else if (action == "upsert") input.action = CatalogAction::Upsert;
            else if (action == "remove") input.action = CatalogAction::Remove;
            else bad("Unknown catalog action");
            input.profile = readProfile(field(request, "profile")); input.id = stringField(request, "id");
            if (auto* entries = field(request, "entries")) {
                auto values = sequence(entries, "Expected catalog entries");
                for (Py_ssize_t i = 0; i < PySequence_Fast_GET_SIZE(values.get()); ++i)
                    input.entries.push_back({readProfile(field(PySequence_Fast_GET_ITEM(values.get(), i), "profile", true)), {}});
            }
            auto output = checked(ColorProfileCatalog{}.execute(input));
            PyRef result(PyList_New(0));
            for (auto& entry : output.entries) {
                PyRef item(PyDict_New()); set(item.get(), "profile", pyProfile(entry.profile)); set(item.get(), "descriptor", pyDescriptor(entry.descriptor));
                if (PyList_Append(result.get(), item.get()) < 0) throw std::runtime_error("Python allocation failed");
            }
            return result.release();
        }
        if (op == "assign") return pyDocument(checked(ProfileAssignment{}.execute({readDocument(field(request, "document", true)), readProfile(field(request, "profile", true))})));
        if (op == "transform") {
            IccTransformRequest input{readImage(field(request, "image", true)), readProfile(field(request, "source_profile", true)),
                readProfile(field(request, "destination_profile", true)), readMode(stringField(request, "destination_mode", "rgb")),
                readIntent(field(request, "intent")), boolean(field(request, "black_point_compensation"))};
            return pyImage(checked(IccColorTransform{}.execute(input)));
        }
        if (op == "convert") {
            ColorModeRequest input{readDocument(field(request, "document", true)), readProfile(field(request, "source_profile")),
                readProfile(field(request, "destination_profile")), readMode(stringField(request, "destination_mode", "rgb"))};
            input.palette = readPalette(field(request, "palette")); input.inks = readInks(field(request, "inks"));
            if (auto* channels = field(request, "destination_channels")) input.destinationChannels = integer(channels, "destination_channels");
            if (auto* threshold = field(request, "bitmap_threshold")) input.bitmapThreshold = number(threshold);
            return pyDocument(checked(DocumentColorModeConverter{}.execute(input)));
        }
        if (op == "proof") return pyImage(checked(SoftProofTransform{}.execute(readProof(request))));
        if (op == "gamut") {
            auto mask = checked(GamutWarningMaskGenerator{}.execute(readProof(request)));
            return PyBytes_FromStringAndSize(reinterpret_cast<const char*>(mask.data()), static_cast<Py_ssize_t>(mask.size()));
        }
        bad("Unknown color operation");
    } catch (const std::invalid_argument& e) {
        PyErr_Clear(); PyErr_SetString(PyExc_ValueError, e.what()); return nullptr;
    } catch (const std::exception& e) {
        if (!PyErr_Occurred()) PyErr_SetString(PyExc_RuntimeError, e.what());
        return nullptr;
    }
}
PyMethodDef methods[] = {{"execute", execute, METH_VARARGS, "Execute one color-management operation."}, {nullptr, nullptr, 0, nullptr}};
PyModuleDef module = {PyModuleDef_HEAD_INIT, "_iicolormanager", "Native color-management bridge.", -1, methods, nullptr, nullptr, nullptr, nullptr};
} // namespace
PyMODINIT_FUNC PyInit__iicolormanager() { return PyModule_Create(&module); }
