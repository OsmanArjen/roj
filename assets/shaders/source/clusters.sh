#ifndef ROJ_CLUSTERS_SH
#define ROJ_CLUSTERS_SH

// Buffer layouts shared by cs_cluster.sc and lights.sh. Keep these in sync with renderer.h.
#define MAX_LIGHTS_PER_CLUSTER 48
#define CLUSTER_STRIDE         49   // uints per cluster: light count, then the light indices
#define LIGHT_STRIDE           4    // vec4s per light

#endif
