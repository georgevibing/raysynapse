// SPDX-License-Identifier: MIT
// The tow line: a unit long cord whose middle hangs. parameters.z = depth of the bow in units.
#include "solid.slang"

void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    v.position = i.position - float3(0, i.parameters.z * (1 - 4 * i.position.x * i.position.x), 0);
}
