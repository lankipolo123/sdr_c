/* TEST-ONLY: checks transit.c's SHA-256 against sha256sum for many
 * lengths (covers the one- and two-block padding cases).
 *   sha_check <len>   prints the hex digest of <len> bytes of 'a'..'z' */
#include "../transit.c"

int main(int argc, char **argv) {
    unsigned char data[300], out[32];
    size_t len, i;
    if (argc != 2) return 2;
    len = (size_t)strtoul(argv[1], NULL, 10);
    if (len > sizeof(data)) return 2;
    for (i = 0; i < len; i++) data[i] = (unsigned char)('a' + i % 26);
    sha256(data, len, out);
    for (i = 0; i < 32; i++) printf("%02x", out[i]);
    printf("\n");
    return 0;
}
