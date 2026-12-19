
#include <iostream>
#include <signal.h>
#include <syslog.h>
#include <unistd.h>

#include <sscma.h>

#include <video.h>

#include "version.h"

#include "node/server.h"

const std::string TAG = "sscma";

using namespace ma;
using namespace ma::node;

static volatile sig_atomic_t g_stop_sig = 0;

static void fatal_signal_handler(int sig) {
    raise(sig);
    _exit(128 + sig);
}

static void stop_signal_handler(int sig) {
    g_stop_sig = sig;
}


void show_version() {
    std::cout << PROJECT_VERSION << std::endl;
    std::cout << "build: " << __DATE__ " " __TIME__ << std::endl;
}

void show_help() {
    std::cout << "Usage: sscma-node [options]\n"
              << "Options:\n"
              << "  -v, --version        Show version\n"
              << "  -h, --help           Show this help message\n"
              << "  -c, --config <file>  Configuration file, default is " << MA_NODE_CONFIG_FILE << "\n"
              << "  --start              Start the service\n"
              << "  --daemon             Run in daemon mode\n"
              << std::endl;
}

int main(int argc, char** argv) {

    openlog("sscma", LOG_CONS | LOG_PERROR, LOG_DAEMON);

    setlogmask(LOG_UPTO(LOG_INFO));

    MA_LOGD("main", "version: %s build: %s", PROJECT_VERSION, __DATE__ " " __TIME__);

    struct sigaction sa_fatal = {};
    sa_fatal.sa_handler = fatal_signal_handler;
    sigemptyset(&sa_fatal.sa_mask);
    sa_fatal.sa_flags = SA_RESETHAND | SA_NODEFER;
    sigaction(SIGSEGV, &sa_fatal, nullptr);
    sigaction(SIGABRT, &sa_fatal, nullptr);
    sigaction(SIGTRAP, &sa_fatal, nullptr);

    struct sigaction sa_stop = {};
    sa_stop.sa_handler = stop_signal_handler;
    sigemptyset(&sa_stop.sa_mask);
    sa_stop.sa_flags = SA_RESTART;
    sigaction(SIGINT, &sa_stop, nullptr);
    sigaction(SIGTERM, &sa_stop, nullptr);
    sigaction(SIGHUP, &sa_stop, nullptr);
    sigaction(SIGQUIT, &sa_stop, nullptr);

    signal(SIGPIPE, SIG_IGN);


    std::string config_file = MA_NODE_CONFIG_FILE;
    bool start_service      = false;
    bool daemon             = false;

    if (argc < 2) {
        show_help();
        return 1;
    }

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];

        if (arg == "-v" || arg == "--version") {
            show_version();
            return 0;
        } else if (arg == "-h" || arg == "--help") {
            show_help();
            return 0;
        } else if (arg == "-c" || arg == "--config") {
            if (i + 1 < argc) {
                config_file = argv[++i];
            } else {
                std::cerr << "Error: Missing argument for --config" << std::endl;
                return 1;
            }
        } else if (arg == "--start") {
            start_service = true;
        } else if (arg == "--daemon") {
            daemon = true;
            start_service = true;
        } else {
            std::cerr << "Error: Unknown option " << arg << std::endl;
            return 1;
        }
    }


    if (start_service) {

        StorageFile* config = new StorageFile();
        config->init(config_file.c_str());

        MA_LOGI(TAG, "starting the service...");
        MA_LOGI(TAG, "version: %s build: %s", PROJECT_VERSION, __DATE__ " " __TIME__);
        MA_LOGI(TAG, "config: %s", config_file.c_str());

        std::string client;
        std::string host;
        int port = 1883;
        std::string user;
        std::string password;

        MA_STORAGE_GET_STR(config, MA_STORAGE_KEY_MQTT_HOST, host, "localhost");
        MA_STORAGE_GET_STR(config, MA_STORAGE_KEY_MQTT_CLIENTID, client, "recamera");
        MA_STORAGE_GET_STR(config, MA_STORAGE_KEY_MQTT_USER, user, "");
        MA_STORAGE_GET_STR(config, MA_STORAGE_KEY_MQTT_PWD, password, "");
        MA_STORAGE_GET_POD(config, MA_STORAGE_KEY_MQTT_PORT, port, 1883);

        if (daemon) {
            char* err;
            pid_t pid;

            pid = fork();
            if (pid < 0) {
                err = strerror(errno);
                MA_LOGE(TAG, "Error in fork: %s", err);
                exit(1);
            }
            if (pid > 0) {
                exit(0);
            }
            if (setsid() < 0) {
                err = strerror(errno);
                MA_LOGE(TAG, "Error in setsid: %s", err);
                exit(1);
            }
        }

        NodeServer server(client);

        server.setStorage(config);

        server.start(host, port, user, password);

        while (!g_stop_sig) {
            usleep(100000);
        }

        MA_LOGE(TAG, "received signal %d", static_cast<int>(g_stop_sig));
        server.stop();
        NodeFactory::clear();
        deinitVideo();
    }

    closelog();
    return g_stop_sig ? 1 : 0;
}
