# CMake script to generate embedded_data.cpp from www/ files
# Embeds all Vue3 frontend files as C++ byte arrays
# Usage: cmake -D WWW_DIR=path/to/dist -D OUTPUT_CPP=path/to/output.cpp -P generate_embedded.cmake

cmake_minimum_required(VERSION 3.20)

if(NOT WWW_DIR OR NOT OUTPUT_CPP)
    message(FATAL_ERROR "Usage: cmake -D WWW_DIR=<dist_dir> -D OUTPUT_CPP=<output.cpp> -P generate_embedded.cmake")
endif()

file(WRITE "${OUTPUT_CPP}" "// Auto-generated embedded www data - DO NOT EDIT\n")
file(APPEND "${OUTPUT_CPP}" "#include <unordered_map>\n")
file(APPEND "${OUTPUT_CPP}" "#include <string>\n")
file(APPEND "${OUTPUT_CPP}" "#include <vector>\n\n")
file(APPEND "${OUTPUT_CPP}" "namespace {\n\n")

# Embed all www/ files
file(GLOB_RECURSE www_files "${WWW_DIR}/*")
foreach(file ${www_files})
    file(RELATIVE_PATH rel_path "${WWW_DIR}" "${file}")
    string(REGEX REPLACE "[^a-zA-Z0-9]" "_" var_name "www_${rel_path}")
    file(READ "${file}" content HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," content "${content}")
    file(APPEND "${OUTPUT_CPP}" "const unsigned char ${var_name}[] = {${content}};\n")
    file(APPEND "${OUTPUT_CPP}" "const size_t ${var_name}_size = sizeof(${var_name});\n\n")
endforeach()

# Build the www files map
file(APPEND "${OUTPUT_CPP}" "struct EmbeddedFile {\n")
file(APPEND "${OUTPUT_CPP}" "    const unsigned char* data;\n")
file(APPEND "${OUTPUT_CPP}" "    size_t size;\n")
file(APPEND "${OUTPUT_CPP}" "};\n\n")

file(APPEND "${OUTPUT_CPP}" "const std::unordered_map<std::string, EmbeddedFile> g_wwwFiles = {\n")
foreach(file ${www_files})
    file(RELATIVE_PATH rel_path "${WWW_DIR}" "${file}")
    string(REGEX REPLACE "[^a-zA-Z0-9]" "_" var_name "www_${rel_path}")
    file(APPEND "${OUTPUT_CPP}" "    {\"${rel_path}\", {${var_name}, ${var_name}_size}},\n")
endforeach()
file(APPEND "${OUTPUT_CPP}" "};\n\n")

# Function to get www file content
file(APPEND "${OUTPUT_CPP}" "} // namespace\n\n")

file(APPEND "${OUTPUT_CPP}" "std::string GetEmbeddedFile(const std::string& path) {\n")
file(APPEND "${OUTPUT_CPP}" "    auto it = g_wwwFiles.find(path);\n")
file(APPEND "${OUTPUT_CPP}" "    if (it == g_wwwFiles.end()) return {};\n")
file(APPEND "${OUTPUT_CPP}" "    return std::string(reinterpret_cast<const char*>(it->second.data), it->second.size);\n")
file(APPEND "${OUTPUT_CPP}" "}\n")