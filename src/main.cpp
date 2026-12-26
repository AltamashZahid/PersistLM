#include "notebook.h"
#include <iostream>
using namespace std;

int main() {
    Notebook nb;
    vector<vector<string>> stories = {
        {"Dog", "Park", "Rain"},
        {"Dog", "Park", "Snow"},
        {"Cat", "Park", "Rain"},
        {"Dog", "Park"},
        {"Dog", "Park", "Snow", "Sun"},
    };
    for (const auto& story : stories) {
        cout << nb.matchPrefix(story) << "\n";  // check first
        nb.insert(story);                       // then save
    }
}