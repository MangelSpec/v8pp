(() => {
    const file = require('file')
    let duplicateRejected = false
    try {
        require('./file')
    } catch (error) {
        duplicateRejected = error instanceof Error && error.message.includes('already')
    }
    if (!duplicateRejected || require('file') !== file) {
        throw new Error('duplicate plugin initialization must preserve the cached module')
    }
    const source = 'v8pp-file-\u03bb.txt'
    const destination = 'v8pp-renamed-\u03bb.txt'
    if (new file.reader(source).is_open() || new file.reader(destination).is_open()) {
        throw new Error('run the file test in an empty directory')
    }
    const writer = new file.writer()
    if (!(writer instanceof file.writer) || writer.open(source + '\0ignored') || !writer.open(source)) {
        throw new Error('file.writer did not validate and open the UTF-8 path')
    }
    writer.println('hello', 'world')
    writer.println('a\0b')
    writer.close()

    if (file.rename(source, destination + '\0ignored') || !file.rename(source, destination)) {
        throw new Error('file.rename failed to move the file to its exact destination')
    }
    const reader = new file.reader(destination)
    if (!reader.is_open() || reader.getln() !== 'hello world' || reader.getln() !== 'a\0b') {
        throw new Error('file.reader did not return the written text')
    }
    reader.close()

    // Leave the destination free on platforms that reject replacement.
    if (!file.rename(destination, source)) {
        throw new Error('file.rename failed after closing the reader')
    }
    const reopened = new file.writer(source)
    if (!reopened.is_open()) {
        throw new Error('file.writer constructor did not reopen the file')
    }
    reopened.close()
})()
