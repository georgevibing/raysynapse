// Data of the sky and its clouds for the programs that draw them into a view.
#ifndef OPEN_SKY_CLOUD_OVER
#define OPEN_SKY_CLOUD_OVER
// Mirrors gpu::detail::CloudOver in cloud-work.hpp.
struct CloudOver {
    float4 depth; // Turns the depth buffer into metres along the axis.
    float4 whole; // xy: exposure of this view over that of the two pictures of the whole sky. z: share of the second.
    float4 moved; // xy: kilometres that the clouds have moved since the last frame, x and z. z: as spot.z, for the second picture.
    float4 flash; // Light of lightning in this frame, exposed.
    float4 used;  // Texels that belong to this view. xy: of the high clouds. zw: of the shafts of light.
    float4 rays;  // Places that keep a ray, across and down, and how many pixels one spans. See open-sky-cloud-rays.slang.
    float4 spot;  // xy: from a point of the view to where the rays of this frame hold their distances. z: extinction per
                  // kilometre of what falls around the eye. w: progress of the change from the clouds of one
                  // weather to those of another one, which have rays of their own.
};
#endif
