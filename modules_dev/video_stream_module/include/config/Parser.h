#pragma once
#include <string>
#include <fstream>

class Parser
{
public:

    struct Output {
        std::string    string_value;
        unsigned long  int_value;
        bool           tipe_of_value; // 0 - string, 1 - int
    };

    Parser(const Parser&)            = delete;
    Parser& operator=(const Parser&) = delete;

    ~Parser();

    static Parser make(const std::string* prop, size_t n,
                       const std::string& path = "Server.conf");
    Output output(size_t i);

private:

    std::string*  propertis;
    size_t        count;
    bool        (*checklist)[2];
    std::ifstream in;
    std::string   line;
    Output*       elements;
    std::string   filepath;

    Parser(const std::string* prop, size_t n, const std::string& path);

    static void first_error_check(const std::string* prop, size_t n);
    void open_file();
    void copy(const std::string* prop, size_t n);
    void create_checklist(size_t n);
    void create_value_mass(size_t n);
    void reading(size_t n);
    bool string_cleaner(size_t i);
    short is_number(size_t i);
    void last_error_check(size_t n);
};