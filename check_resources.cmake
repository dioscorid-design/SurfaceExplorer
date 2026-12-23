# Toglie le risorse compilate a meta', perche' la build le rifaccia.
# Lo lancia CMakeLists.txt prima di ogni build col generatore Xcode:
#   cmake -DAUTOGEN_DIR=<build>/SurfaceExplorer_autogen -P check_resources.cmake
#
# rcc scrive resources.qrc in un file C++ di 400 MB (qrc_resources_CMAKE_.cpp,
# uno per configurazione). Se la build si interrompe mentre scrive, il file resta
# vuoto o tronco ma con la data nuova: le build dopo lo credono aggiornato, e
# l'app esce SENZA risorse e senza alcun errore (all'avvio: "missing part of its
# built-in data"). Succede quando cambia CMakeLists.txt: la build rigenera il
# progetto, e Xcode la ferma. Visto il 2026-11-22 e il 2026-12-23.
#
# Un file finito termina con #endif. Con quello tronco va via anche il file che
# lo include: e' lui l'uscita dichiarata a Xcode, che senza rilancia rcc.
file(GLOB _generated "${AUTOGEN_DIR}/include*/*/qrc_*_CMAKE_.cpp")
foreach(_file IN LISTS _generated)
    file(SIZE "${_file}" _size)
    set(_tail "")
    if(_size GREATER 64)
        math(EXPR _offset "${_size} - 64")
        file(READ "${_file}" _tail OFFSET ${_offset})
    endif()
    if(NOT _tail MATCHES "#endif[ \t\r\n]*$")
        get_filename_component(_folder "${_file}" DIRECTORY)
        get_filename_component(_checksum "${_folder}" NAME)
        get_filename_component(_name "${_file}" NAME)
        string(REPLACE "_CMAKE_.cpp" ".cpp" _wrapper "${_name}")
        message(STATUS "Risorse incomplete (${_size} byte), da rifare: ${_file}")
        file(REMOVE "${_file}" "${AUTOGEN_DIR}/${_checksum}/${_wrapper}")
    endif()
endforeach()
