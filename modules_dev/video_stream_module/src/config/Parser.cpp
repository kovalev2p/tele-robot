// TODO: заменить сырые массивы (new[]/delete[]) на std::vector для безопасности.
// Пока что код оставлен как есть, чтобы минимизировать изменения при переносе.

#include "config/Parser.h"
#include <iostream>
#include <algorithm>
#include <stdexcept>
#include <string_view>

Parser::Parser(const std::string* prop, size_t n, const std::string& path)
    : propertis(nullptr), count(n), checklist(nullptr), elements(nullptr), filepath(path)
{
    try
    {
        open_file();
        copy(prop, n);
        create_checklist(n);
        create_value_mass(n);
        reading(n);
        last_error_check(n);
    }
    catch (...)
    {
        delete[] propertis;
        delete[] checklist;
        delete[] elements;

        if (in.is_open()) in.close();
        throw;
    }
}

Parser::~Parser()
{
    delete[] propertis;
    delete[] checklist;
    delete[] elements;
}

void Parser::first_error_check(const std::string* prop, size_t n)
{
    if (prop == nullptr)
        throw std::invalid_argument("prop не может быть nullptr");
    if (n == 0)
        throw std::invalid_argument("длина массива не может быть 0");
}

void Parser::open_file()
{
    in.open(filepath);
    if (!in.is_open())
        throw std::logic_error("Ошибка чтения конфигурационного файла: " + filepath);
}

void Parser::copy(const std::string* prop, size_t n)
{
    propertis = new std::string[n];
    for (size_t i = 0; i < n; i++)
        propertis[i] = prop[i];
}

void Parser::create_checklist(size_t n)
{
    checklist = new bool[n][2];
    for (size_t i = 0; i < n; i++)
    {
        checklist[i][0] = 0; // наличие поля
        checklist[i][1] = 1; // наличие ошибки (default: true, т.к. не подтверждено)
    }
}

void Parser::create_value_mass(size_t n)
{
    elements = new Output[n];
    for (size_t i = 0; i < n; i++)
    {
        elements[i].int_value    = -1;
        elements[i].string_value = "";
        elements[i].tipe_of_value = 0;
    }
}

bool Parser::string_cleaner(size_t i)
{
    line.erase(0, propertis[i].size());

    size_t first = line.find_first_not_of(" \t");
    if (first != std::string::npos)
        line.erase(0, first);

    if (line.find("//") != std::string::npos)
        line.erase(line.find("//"), line.size());

    size_t last = line.find_last_not_of(" \t\n\r\f\v");
    if (last == std::string_view::npos)
        return 1; // поле не содержит аргумент

    line.erase(last + 1, line.size());
    return 0;
}

short Parser::is_number(size_t i)
{
    try
    {
        std::size_t pos;
        elements[i].int_value = std::stoul(line, &pos);

        if (pos == line.length())
        {
            elements[i].tipe_of_value = 1;
            return 1;
        }
        else
        {
            elements[i].string_value = line;
            return 0;
        }
    }
    catch (const std::invalid_argument&)
    {
        elements[i].string_value = line;
        return 0;
    }
    catch (const std::out_of_range&)
    {
        return -1;
    }
}

void Parser::reading(size_t n)
{
    while (std::getline(in, line))
    {
        for (size_t i = 0; i < n; i++)
        {
            if (line.find(propertis[i]) == 0 && checklist[i][0] == 0)
            {
                checklist[i][0] = 1;

                if (string_cleaner(i) == 1)
                {
                    std::cerr << "Ошибка: поле " << propertis[i] << " не содержит аргумент!\n";
                    checklist[i][1] = 1;
                    break;
                }

                if (is_number(i) == -1)
                {
                    std::cerr << "Ошибка: число вне диапазона unsigned long!\n";
                    checklist[i][1] = 1;
                    break;
                }

                checklist[i][1] = 0;
                break;
            }
            else if (line.find(propertis[i]) == 0 && checklist[i][0] == 1)
            {
                checklist[i][1] = 1; // дублирование поля
                break;
            }
        }
    }
    in.close();
}

Parser::Output Parser::output(size_t i)
{
    return elements[i];
}

void Parser::last_error_check(size_t n)
{
    for (size_t i = 0; i < n; i++)
    {
        if (checklist[i][1] == 1)
            throw std::invalid_argument("Неверные данные конфигурационного файла");
    }
}

Parser Parser::make(const std::string* prop, size_t n, const std::string& path)
{
    first_error_check(prop, n);
    return Parser(prop, n, path);
}