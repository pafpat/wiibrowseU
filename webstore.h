// Stockage des sites (localStorage). Aucune dependance a la console : teste sur PC par tests/store-test.cpp.
#include <cstdio>
#include <map>
#include <string>

namespace webstore {

static const size_t QUOTA = 1024 * 1024; // par site

struct Store {
    std::map<std::string, std::string> values;
    size_t used = 0;
    bool loaded = false, dirty = false;

    const std::string *get(const std::string &key) const {
        auto it = values.find(key);
        return it == values.end() ? nullptr : &it->second;
    }
    bool set(const std::string &key, const std::string &value) {
        const std::string *old = get(key);
        const size_t after = used - (old ? key.size() + old->size() : 0) + key.size() + value.size();
        if (after > QUOTA || (!old && values.size() >= 2000)) return false;
        if (old && *old == value) return true;
        values[key] = value;
        used = after;
        dirty = true;
        return true;
    }
    void remove(const std::string &key) {
        const std::string *old = get(key);
        if (!old) return;
        used -= key.size() + old->size();
        values.erase(key);
        dirty = true;
    }
    void clear() {
        if (!values.empty()) dirty = true;
        values.clear();
        used = 0;
    }
    // format : "longueurCle longueurValeur\n" puis la cle et la valeur
    void load(const std::string &file) {
        loaded = true;
        FILE *f = fopen(file.c_str(), "rb");
        if (!f) return;
        unsigned long k = 0, v = 0;
        while (fscanf(f, "%lu %lu", &k, &v) == 2 && fgetc(f) == '\n' && k <= QUOTA && v <= QUOTA) {
            std::string key(k, 0), value(v, 0);
            if ((k && fread(&key[0], 1, k, f) != k) || (v && fread(&value[0], 1, v, f) != v)) break;
            set(key, value);
        }
        fclose(f);
        dirty = false;
    }
    void save(const std::string &file) {
        dirty = false;
        if (values.empty()) { std::remove(file.c_str()); return; }
        FILE *f = fopen(file.c_str(), "wb");
        if (!f) return;
        for (const auto &e : values) {
            fprintf(f, "%lu %lu\n", (unsigned long) e.first.size(), (unsigned long) e.second.size());
            fwrite(e.first.data(), 1, e.first.size(), f);
            fwrite(e.second.data(), 1, e.second.size(), f);
        }
        fclose(f);
    }
};

// "https://exemple.test:443" -> nom de fichier
static std::string fileName(const std::string &origin) {
    std::string out;
    for (char c : origin.substr(0, 120)) out += isalnum((unsigned char) c) || c == '.' || c == '-' ? c : '_';
    return out;
}
}
