/*
 * Copyright (c) 2020-2022 Arm Limited. All rights reserved.
 * Copyright 2020-2022 NXP
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0 (the License); you may
 * not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an AS IS BASIS, WITHOUT
 * WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <ethosu.hpp>
#include <uapi/ethosu.h>

#include <fstream>
#include <iomanip>
#include <iostream>
#include <list>
#include <stdio.h>
#include <string>
#include <unistd.h>

#include "common/pre_post_processing.h"

using namespace std;
using namespace EthosU;

namespace {
int64_t defaultTimeout = 60000000000;

void help(const string exe) {
    cerr << "Usage: " << exe << " [ARGS]\n";
    cerr << "\n";
    cerr << "Arguments:\n";
    cerr << "    -h --help       Print this help message.\n";
    cerr << "    -n --network    File to read network from.\n";
    cerr << "       --index      Network model index, stored in firmware binary.\n";
    cerr << "    -i --ifm        File to read IFM from.\n";
    cerr << "    -o --ofm        File to write IFM to.\n";
    cerr << "    -l --lbl        Lables file.\n";
    cerr << "    -P --pmu [0.." << Inference::getMaxPmuEventCounters() << "] eventid.\n";
    cerr << "                    PMU counter to enable followed by eventid, can be passed multiple times.\n";
    cerr << "    -C --cycles     Enable cycle counter for inference.\n";
    cerr << "    -t --timeout    Timeout in nanoseconds (default " << defaultTimeout << ").\n";
    cerr << endl;
}

// Takes a file name, and loads a list of labels from it, one per line, and
// returns a vector of the strings. It pads with empty strings so the length
// of the result is a multiple of 16, because our model expects that.
int readLabelsFile(const string& file_name, std::vector<string>* result,
                      size_t* found_label_count) {
  std::ifstream file(file_name);
  if (!file) {
          return -1;
  }
  result->clear();
  string line;
  while (std::getline(file, line)) {
    result->push_back(line);
  }
  *found_label_count = result->size();
  return 0;
}

void rangeCheck(const int i, const int argc, const string arg) {
    if (i >= argc) {
        cerr << "Error: Missing argument to '" << arg << "'" << endl;
        exit(1);
    }
}

shared_ptr<Buffer> allocAndFill(Device &device, const string filename) {
    ifstream stream(filename, ios::binary);
    if (!stream.is_open()) {
        cerr << "Error: Failed to open '" << filename << "'" << endl;
        exit(1);
    }

    stream.seekg(0, ios_base::end);
    size_t size = stream.tellg();
    stream.seekg(0, ios_base::beg);

    shared_ptr<Buffer> buffer = make_shared<Buffer>(device, size);
    buffer->resize(size);
    stream.read(buffer->data(), size);

    return buffer;
}

shared_ptr<Inference> createInference(Device &device,
                                      shared_ptr<Network> &network,
                                      const string &filename,
                                      const std::vector<uint8_t> &counters,
                                      bool enableCycleCounter) {
    MemoryLayout layout;
    // Create arena buffers
    size_t arena_buffer_size = DEFAULT_ARENA_SIZE_OF_MB << 20;
    auto arenaBuffer = make_shared<Buffer>(device, arena_buffer_size);
    arenaBuffer->resize(arena_buffer_size);

    // Setup input buffer layout and get input data
    layout.input_count = network->getInputCount();
    for (int i = 0; i < layout.input_count; i ++) {
        layout.input_offset[i] = network->getInputDataOffset(i);
        layout.input_size[i] = network->getIfmDims()[i];

        auto inputType = network->getIfmTypes()[i];
        auto inputShape = network->getIfmShapes()[i];
	auto input_ptr = arenaBuffer->data() + layout.input_offset[i];
        switch (inputType) {
            case TensorType::TensorType_UINT8:
                getInputFromFile<uint8_t>(filename, (uint8_t*)input_ptr, inputShape);
                break;
            case TensorType::TensorType_INT8:
                getInputFromFile<int8_t>(filename, (int8_t*)input_ptr, inputShape);
                break;
            case TensorType::TensorType_FLOAT32:
                getInputFromFile<float>(filename, (float*)input_ptr, inputShape);
                break;
            default:
                cerr << "Unknown input tensor data type" << endl;
                exit(1);
        }
    }

    // Setup output buffer layout
    layout.output_count = network->getOutputCount();
    for (int i = 0; i < layout.output_count; i ++) {
        layout.output_offset[i] = network->getOutputDataOffset(i);
        layout.output_size[i] = network->getOfmDims()[i];
    printf("output offset(%d)..size(%d)....\n", layout.output_offset[i], layout.output_size[i]);
    }

    return make_shared<Inference>(network, arenaBuffer, counters, enableCycleCounter, layout);
}

ostream &operator<<(ostream &os, Buffer &buf) {
    char *c         = buf.data();
    const char *end = c + buf.size();

    while (c < end) {
        os << hex << setw(2) << static_cast<int>(*c++) << " " << dec;
    }

    return os;
}

} // namespace

int main(int argc, char *argv[]) {
    const string exe = argv[0];
    string networkArg;
    int networkIndex = -1;
    list<string> ifmArg;
    vector<uint8_t> enabledCounters(Inference::getMaxPmuEventCounters());
    string ofmArg;
    string devArg = "/dev/ethosu0";
    string lblArg = "labels.txt";
    std::vector<string> labels;
    size_t labelCount;
    int64_t timeout         = defaultTimeout;
    bool enableCycleCounter = false;

    for (int i = 1; i < argc; ++i) {
        const string arg(argv[i]);

        if (arg == "-h" || arg == "--help") {
            help(exe);
            exit(1);
        } else if (arg == "--network" || arg == "-n") {
            rangeCheck(++i, argc, arg);
            networkArg = argv[i];
        } else if (arg == "--index") {
            rangeCheck(++i, argc, arg);
            networkIndex = stoi(argv[i]);
        } else if (arg == "--ifm" || arg == "-i") {
            rangeCheck(++i, argc, arg);
            ifmArg.push_back(argv[i]);
        } else if (arg == "--ofm" || arg == "-o") {
            rangeCheck(++i, argc, arg);
            ofmArg = argv[i];
	} else if (arg == "--dev" || arg == "-d") {
            rangeCheck(++i, argc, arg);
            devArg = argv[i];
        } else if (arg == "--lbl" || arg == "-l") {
            rangeCheck(++i, argc, arg);
            lblArg = argv[i];
        } else if (arg == "--timeout" || arg == "-t") {
            rangeCheck(++i, argc, arg);
            timeout = stoll(argv[i]);
        } else if (arg == "--pmu" || arg == "-P") {
            unsigned pmu = 0, event = 0;
            rangeCheck(++i, argc, arg);
            pmu = stoi(argv[i]);

            rangeCheck(++i, argc, arg);
            event = stoi(argv[i]);

            if (pmu >= enabledCounters.size()) {
                cerr << "PMU out of bounds!" << endl;
                help(exe);
                exit(1);
            }
            cout << argv[i] << " -> Enabling " << pmu << " with event " << event << endl;
            enabledCounters[pmu] = event;
        } else if (arg == "--cycles" || arg == "-C") {
            enableCycleCounter = true;
        } else {
            cerr << "Error: Invalid argument '" << arg << "'" << endl;
            help(exe);
            exit(1);
        }
    }

    if (networkArg.empty()) {
        cerr << "Error: Missing 'network' argument" << endl;
        exit(1);
    }

    if (ifmArg.empty()) {
        cerr << "Error: Missing 'ifm' argument" << endl;
        exit(1);
    }

    if (ofmArg.empty()) {
        cerr << "Error: Missing 'ofm' argument" << endl;
        exit(1);
    }

    if (readLabelsFile(lblArg, &labels, &labelCount) != 0) {
        cerr << "Error: Can't read labels file " << lblArg << endl;
        exit(1);
    }

    try {
        Device device(devArg.c_str());

        cout << "Send Ping" << endl;
        device.ioctl(ETHOSU_IOCTL_PING);

        cout << "Send version request" << endl;
        device.ioctl(ETHOSU_IOCTL_VERSION_REQ);

        cout << "Send capabilities request" << endl;
        Capabilities capabilities = device.capabilities();

        cout << "Capabilities:" << endl
             << "\tversion_status:" << unsigned(capabilities.hwId.versionStatus) << endl
             << "\tversion:" << capabilities.hwId.version << endl
             << "\tproduct:" << capabilities.hwId.product << endl
             << "\tarchitecture:" << capabilities.hwId.architecture << endl
             << "\tdriver:" << capabilities.driver << endl
             << "\tmacs_per_cc:" << unsigned(capabilities.hwCfg.macsPerClockCycle) << endl
             << "\tcmd_stream_version:" << unsigned(capabilities.hwCfg.cmdStreamVersion) << endl
             << "\tcustom_dma:" << std::boolalpha << capabilities.hwCfg.customDma << endl;

        /* Create network */
        cout << "Create network" << endl;

        shared_ptr<Network> network;

        if (networkIndex < 0) {
            shared_ptr<Buffer> networkBuffer = allocAndFill(device, networkArg);
            network                          = make_shared<Network>(device, networkBuffer);
        } else {
            network = make_shared<Network>(device, networkIndex);
        }

        /* Create one inference per IFM */
        list<shared_ptr<Inference>> inferences;
        for (auto &filename : ifmArg) {
            cout << "Create inference" << endl;
            inferences.push_back(createInference(device, network, filename, enabledCounters, enableCycleCounter));
        }

        int ofmIndex = 0;
        for (auto &inference : inferences) {
            /* make sure the wait completes ok */
            try {
                cout << "Wait for inference" << endl;
                bool timedout = inference->invoke(timeout);
                if (timedout) {
                    cout << "Inference timed out, cancelling it" << endl;
                    bool aborted = inference->cancel();
                    if (!aborted || inference->status() != InferenceStatus::ABORTED) {
                        cout << "Inference cancellation failed" << endl;
                    }
                }
            } catch (std::exception &e) {
                cout << "Failed to wait for or to cancel inference: " << e.what() << endl;
                exit(1);
            }

            cout << "Inference status: " << inference->status() << endl;

            if (inference->status() == InferenceStatus::OK) {
                string ofmFilename = ofmArg + "." + to_string(ofmIndex);
                ofstream ofmStream(ofmFilename, ios::binary);
                if (!ofmStream.is_open()) {
                    cerr << "Error: Failed to open '" << ofmFilename << "'" << endl;
                    exit(1);
                }

		auto arenaBuffer = inference->getArenaBuffer();
		auto output_count = network->getOutputCount();
		auto output_size = network->getOfmDims();

                /* The inference completed and has ok status */
                for (int i = 0; i < network->getOutputCount(); i ++) {
                    cout << "Output size: " << output_size[i] << endl;
                    ofmStream.write(arenaBuffer->data() + network->getOutputDataOffset(i), output_size[i]);
                }

                ofmStream.flush();

                /* Process the inference result */
                InferenceResult results;
                if (output_count > 1 ) {
                    //for ssd model
                    std::vector<void*> outputData;
                    for (int i = 0; i < network->getOutputCount(); i ++) {
                        outputData.push_back(arenaBuffer->data() + network->getOutputDataOffset(i));
                    }
                    results = getBoundingBoxes(outputData, 4);
                } else {
                    size_t count = network->getOfmShapes()[0][1];
                    // for image classification model
                    auto data = arenaBuffer->data() + network->getOutputDataOffset(0);
                    switch (network->getOfmTypes()[0]) {
                        case TensorType::TensorType_UINT8:
                            results = getTopN<uint8_t>((uint8_t*)data, 0.23, count, 0, 255.0);
                            break;
                        case TensorType::TensorType_INT8:
                            results = getTopN<int8_t>((int8_t*)data, 0.23, count, 128, 255.0);
                        break;
                        case TensorType::TensorType_FLOAT32:
                            results = getTopN<float>((float*)data, 0.23, count, 0, 1.0);
                             break;
                        default:
                            cerr << "Unknown output tensor data type" << endl;
                            exit(1);
                    }
                }
                /* Display the inference results */
                for (auto result : results) {
                    cout << "\nDetected: " << labels[std::get<0>(result)] << ", confidence:"
                         << (int)(std::get<1>(result) * 100) << endl;

                    auto pos = std::get<2>(result);
                    if(pos.size() != 0) {
                         cout << "Location: ymin: " << pos[0] << ", xmin " << pos[1]
                              << ", ymax " << pos[2] << ", xmax " << pos[3] << endl;
                    }
                }


                /* Read out PMU counters if configured */
                if (std::count(enabledCounters.begin(), enabledCounters.end(), 0) <
                    Inference::getMaxPmuEventCounters()) {

                    const std::vector<uint32_t> pmus = inference->getPmuCounters();
                    cout << "PMUs : [";
                    for (auto p : pmus) {
                        cout << " " << p;
                    }
                    cout << " ]" << endl;
                }
                if (enableCycleCounter)
                    cout << "Cycle counter: " << inference->getCycleCounter() << endl;
            }

            ofmIndex++;
        }
    } catch (Exception &e) {
        cerr << "Error: " << e.what() << endl;
        return 1;
    }

    return 0;
}
