#include <iostream>
#include <vector>
#include <assert.h>
#include "1.hpp"
using namespace std;
int main(void) {
    {
        UniqueFd x(64);
        assert(x.get() == 64);
        UniqueFd y(move(x));
        assert(x.get() == -1 && y.get() == 64);
        y.reset(10);

        assert(y.get() == 10);
        y.reset();
        assert(y.get() == -1);
        vector<UniqueFd> v;
        UniqueFd p(10);
        v.push_back(move(p));
        assert(v[0].get() == 10 && p.get() == -1);
        UniqueFd z(0);
        assert(bool(z) == true && z.get() == 0);
    }
    cout << "all pass\n";
    return 0;
}