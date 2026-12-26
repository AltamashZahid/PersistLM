#pragma once
#include <set>
#include <string>
#include <vector>

class Notebook {
public:
    void insert(const std::vector<std::string>& pages);
    int matchPrefix(const std::vector<std::string>& pages) const;
    void print() const;

private:
    std::set<unsigned long long> seen;
};