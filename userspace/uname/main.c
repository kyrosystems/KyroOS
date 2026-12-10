#include <kyroolib.h>

int main(int argc, char **argv) {
    if (argc > 1 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        print("Usage: uname [-a | -s | -r | -m]\n");
        print("Print system information.\n");
        print_flush();
        return 0;
    }
    int show_all = 0;
    int show_kernel = 0;
    int show_nodename = 0;
    int show_release = 0;
    int show_version = 0;
    int show_machine = 0;
    int show_processor = 0;

    if (argc > 1) {
        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "-a") == 0) show_all = 1;
            else if (strcmp(argv[i], "-s") == 0) show_kernel = 1;
            else if (strcmp(argv[i], "-n") == 0) show_nodename = 1;
            else if (strcmp(argv[i], "-r") == 0) show_release = 1;
            else if (strcmp(argv[i], "-v") == 0) show_version = 1;
            else if (strcmp(argv[i], "-m") == 0) show_machine = 1;
            else if (strcmp(argv[i], "-p") == 0) show_processor = 1;
        }
    }

    if (!show_all && !show_kernel && !show_nodename && !show_release && 
        !show_version && !show_machine && !show_processor) {
        show_all = 1;
    }

    kyro_os_version_t ver;
    kyro_get_os_version(&ver);
    char host[64] = "kyroos";
    gethostname(host, sizeof(host));

    if (show_all || show_kernel) {
        print(ver.name);
    }
    if (show_all || show_nodename) {
        print(" ");
        print(host);
    }
    if (show_all || show_release) {
        print(" ");
        print(ver.version);
    }
    if (show_all || show_version) {
        print(" ");
        print(ver.codename);
    }
    if (show_all || show_machine) {
        print(" x86_64");
    }
    if (show_all || show_processor) {
        print(" x86_64");
    }

    print("\n");
    return 0;
}
