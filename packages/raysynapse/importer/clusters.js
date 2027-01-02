// The importer of the page makes no clusters for virtual geometry. That would double the time a player waits for
// a model and add another decoder to the download. Import a pack ahead of time for them.
export const clustersReady = Promise.resolve();
export const dense = () => false;
export const clusterMesh = () => { throw Error('The browser importer cannot create clusters. Import the model to a pack ahead of time'); };
export const cutClusters = clusterMesh;
