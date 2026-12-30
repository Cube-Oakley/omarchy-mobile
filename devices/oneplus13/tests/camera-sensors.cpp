// SPDX-License-Identifier: MIT
// Exercise the actual libcamera 0.7.2 helpers, properties and installed YAML.
#include <iostream>
#include <string>

#include <libcamera/base/file.h>
#include <libcamera/internal/camera_sensor_properties.h>
#include <libcamera/internal/yaml_parser.h>
#include "camera_sensor_helper.h"

using namespace libcamera;

struct Sensor {
    const char *name;
    unsigned int pitchNm;
    unsigned int unity;
    unsigned int twice;
    bool hasLens;
};

static bool check(const Sensor &sensor, const std::string &dir)
{
    auto helper = ipa::CameraSensorHelperFactoryBase::create(sensor.name);
    const auto *properties = CameraSensorProperties::get(sensor.name);
    if (!helper || !properties || helper->blackLevel() != 4096 ||
        properties->unitCellSize != Size(sensor.pitchNm, sensor.pitchNm))
        return false;
    if (helper->gain(sensor.unity) != 1.0 || helper->gain(sensor.twice) != 2.0 ||
        helper->gainCode(1.0) != sensor.unity || helper->gainCode(2.0) != sensor.twice)
        return false;
    if (std::string(sensor.name) == "imx615" &&
        (helper->gain(1008) != 64.0 || helper->gainCode(64.0) != 1008))
        return false;

    File file(dir + "/" + sensor.name + ".yaml");
    if (!file.open(File::OpenModeFlag::ReadOnly))
        return false;
    auto data = YamlParser::parse(file);
    if (!data || (*data)["version"].get<int>() != 1)
        return false;
    const auto &algorithms = (*data)["algorithms"];
    if (!algorithms.isList())
        return false;
    bool af = false, awb = false, agc = false;
    for (const ValueNode &entry : algorithms.asList()) {
        af |= entry.contains("Af");
        awb |= entry.contains("Awb");
        agc |= entry.contains("Agc");
    }
    return agc && awb && af == sensor.hasLens;
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    const Sensor sensors[] = {
        {"imx615", 800, 0, 512, false},
        {"lyt600", 800, 0, 8192, true},
        {"lyt808", 1120, 0, 8192, true},
        {"s5kjn5", 640, 32, 64, true},
    };
    for (const Sensor &sensor : sensors) {
        if (!check(sensor, argv[1])) {
            std::cerr << "Sensor check failed for " << sensor.name << '\n';
            return 1;
        }
        std::cout << sensor.name << " helper, gain, pixel pitch and tuning passed\n";
    }
}
