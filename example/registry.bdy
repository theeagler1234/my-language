# registry.bdy
#Pname is project name
Pname: "example-project"
#Pversion is the version, strict N.N.N version mapping
Pversion: "0.1.0"

dependencies: [] #none! if you did have them, list them here by their name in the source projects registry.bdy

#directory mappings
dir: {
    [src]: "example/src"
    [ref]: "example/dependencies"
}
